#pragma once
// IS-IS constants, enumerations and architectural values (spec-isis.md section 2).
//
// The numeric values are part of the interface we reproduce: `Level` is a bitmask, so
// `system_type & level` is how the model tests whether a level is active, and the PDU type
// values are the model's own contiguous 0-based ordering (NOT the ISO 10589 codes 15..27).
#include <cstdint>
#include <string_view>

namespace netlab::isis {

// ---- interrupt codes (spec 2.1) ---------------------------------------------------------------
namespace code {
inline constexpr int kInit = -1;                 // first invocation of an interface/neighbour child
inline constexpr int kStart = 0;                 // self interrupt at the IS-IS start time
inline constexpr int kL1RteTableCalc = 1;        // route calc, both address families
inline constexpr int kL2RteTableCalc = 2;        // declared; never scheduled (spec 2.1 note)
inline constexpr int kMessageRcvd = 3;           // parent -> interface child: a PDU arrived
inline constexpr int kLsL1FailRecover = 4;
inline constexpr int kLsL2FailRecover = 5;
inline constexpr int kLsL1IntfChange = 6;
inline constexpr int kLsL2IntfChange = 7;
inline constexpr int kLsL1NbrChange = 8;
inline constexpr int kLsL2NbrChange = 9;
inline constexpr int kLsL1SigChange = 10;
inline constexpr int kLsL2ExtRoute = 11;
inline constexpr int kInterfaceDown = 20;
inline constexpr int kInterfaceUp = 21;
inline constexpr int kWaitTimer = 22;
inline constexpr int kNeighborChange = 23;
inline constexpr int kIihRcvd = 30;              // interface -> neighbour (point-to-point IIH)
inline constexpr int kLanTwoWay = 31;            // LAN IIH that lists us
inline constexpr int kLanOneWay = 32;            // LAN IIH that does not list us
inline constexpr int kIshNotMatch = 33;          // declared, never used by the model
inline constexpr int kKillNbr = 34;
inline constexpr int kL1Ipv4RteTableCalc = 40;
inline constexpr int kL1Ipv6RteTableCalc = 41;

// The two classification macros of spec 2.1.
constexpr bool is_l1_change(int c) {
    return c == kLsL1FailRecover || c == kLsL1IntfChange || c == kLsL1NbrChange || c == kLsL1SigChange;
}
constexpr bool is_l2_change(int c) {
    return c == kLsL2FailRecover || c == kLsL2IntfChange || c == kLsL2NbrChange || c == kLsL2ExtRoute;
}
}  // namespace code

// ---- levels, states and types (spec 2.2) ------------------------------------------------------
// A bitmask: Level_1_2 satisfies both `& Level_1` and `& Level_2` tests.
enum class Level : std::uint8_t { None = 0, L1 = 1, L2 = 2, L1L2 = 3 };
constexpr std::uint8_t raw(Level l) { return static_cast<std::uint8_t>(l); }
constexpr bool has_level(Level set, Level one) { return (raw(set) & raw(one)) != 0; }
constexpr Level level_or(Level a, Level b) { return static_cast<Level>(raw(a) | raw(b)); }
constexpr Level level_and(Level a, Level b) { return static_cast<Level>(raw(a) & raw(b)); }
std::string_view to_string(Level l);

// The per-interface FSM index: one FSM per (interface, level).
enum class IntfLevel : std::uint8_t { L1 = 0, L2 = 1 };
inline constexpr std::size_t kIntfLevelMax = 2;
constexpr IntfLevel intf_level_of(Level l) { return l == Level::L2 ? IntfLevel::L2 : IntfLevel::L1; }
constexpr Level level_of(IntfLevel l) { return l == IntfLevel::L2 ? Level::L2 : Level::L1; }
constexpr std::size_t index_of(IntfLevel l) { return static_cast<std::size_t>(l); }

enum class IntfType : std::uint8_t { P2P = 0, Broadcast = 1 };
enum class DisStatus : std::uint8_t { Dis = 0, DisOther = 1 };

enum class IntfState : std::uint8_t { Down = 0, Up, P2P, Waiting, CalcDis, Dis, DisOther, Loopback };
std::string_view to_string(IntfState s);

enum class NbrState : std::uint8_t { Down = 0, Initializing, Up };
std::string_view to_string(NbrState s);

// Route types, ordered by preference: a numerically smaller type is better (spec 14.4).
enum class RteType : std::uint8_t { L1Internal = 1, L2Internal = 2, External = 3 };
std::string_view to_string(RteType t);

// Address-family support, a bitmask.
enum class IpSupport : std::uint8_t { None = 0, Ipv4 = 1, Ipv6 = 2, Both = 3 };
constexpr std::uint8_t raw(IpSupport s) { return static_cast<std::uint8_t>(s); }
constexpr bool supports(IpSupport set, IpSupport one) { return (raw(set) & raw(one)) != 0; }
constexpr IpSupport support_or(IpSupport a, IpSupport b) {
    return static_cast<IpSupport>(raw(a) | raw(b));
}
constexpr IpSupport support_and(IpSupport a, IpSupport b) {
    return static_cast<IpSupport>(raw(a) & raw(b));
}

enum class Topology : std::uint8_t { Ipv4 = 0, Ipv6 = 1 };
inline constexpr std::size_t kNumTopology = 2;
constexpr std::size_t index_of(Topology t) { return static_cast<std::size_t>(t); }
constexpr IpSupport support_of(Topology t) { return t == Topology::Ipv4 ? IpSupport::Ipv4 : IpSupport::Ipv6; }

enum class GraphType : std::uint8_t { Metric = 0, TeMetric = 1, Delay = 2 };

// The model's own contiguous PDU type ordering (spec 2.2): NOT the ISO 10589 type codes.
enum class PduType : std::int8_t {
    Invalid = -1,
    L1LanIih = 0,
    L2LanIih = 1,
    P2PIsh = 2,
    P2PIih = 3,
    L1Lsp = 4,
    L2Lsp = 5,
    L1Csnp = 6,
    L2Csnp = 7,
    L1Psnp = 8,
    L2Psnp = 9,
    Max = 10,
};
std::string_view to_string(PduType t);
constexpr bool is_iih(PduType t) {
    return t == PduType::L1LanIih || t == PduType::L2LanIih || t == PduType::P2PIih;
}
constexpr bool is_lan_iih(PduType t) { return t == PduType::L1LanIih || t == PduType::L2LanIih; }
constexpr bool is_lsp(PduType t) { return t == PduType::L1Lsp || t == PduType::L2Lsp; }
constexpr bool is_csnp(PduType t) { return t == PduType::L1Csnp || t == PduType::L2Csnp; }
constexpr bool is_psnp(PduType t) { return t == PduType::L1Psnp || t == PduType::L2Psnp; }
constexpr bool is_snp(PduType t) { return is_csnp(t) || is_psnp(t); }
// The level a PDU type belongs to; Level::None for the level-agnostic ISH.
constexpr Level level_of(PduType t) {
    switch (t) {
        case PduType::L1LanIih:
        case PduType::L1Lsp:
        case PduType::L1Csnp:
        case PduType::L1Psnp: return Level::L1;
        case PduType::L2LanIih:
        case PduType::L2Lsp:
        case PduType::L2Csnp:
        case PduType::L2Psnp: return Level::L2;
        default: return Level::None;
    }
}
constexpr PduType lan_iih_of(Level l) { return l == Level::L2 ? PduType::L2LanIih : PduType::L1LanIih; }
constexpr PduType lsp_of(Level l) { return l == Level::L2 ? PduType::L2Lsp : PduType::L1Lsp; }
constexpr PduType csnp_of(Level l) { return l == Level::L2 ? PduType::L2Csnp : PduType::L1Csnp; }
constexpr PduType psnp_of(Level l) { return l == Level::L2 ? PduType::L2Psnp : PduType::L1Psnp; }

enum class LspFlag : std::uint8_t { Srm = 0, Ssn = 1 };

// ---- metric limits and metric style (spec 2.3) ------------------------------------------------
inline constexpr int kMetricStyleNarrow = 1;
inline constexpr int kMetricStyleWide = 2;
inline constexpr int kMetricStyleBoth = 3;
inline constexpr std::uint32_t kMaxLinkMetricNarrow = 63u;
inline constexpr std::uint32_t kMaxPathMetricNarrow = 1023u;
inline constexpr std::uint32_t kMaxLinkMetricWide = 16777215u;
inline constexpr std::uint32_t kMaxPathMetricWide = 4261412864u;  // 2^32 - 2^25
inline constexpr std::uint32_t kInvalidMetric = 4294967295u;      // 2^32 - 1

// ---- system and LSP option bitmasks (spec 2.4) ------------------------------------------------
namespace sys_opt {
inline constexpr std::uint8_t kWideMetricsL1 = 1u << 0;
inline constexpr std::uint8_t kWideMetricsL2 = 1u << 1;
inline constexpr std::uint8_t kHelloPadding = 1u << 2;   // set, never tested
inline constexpr std::uint8_t kStickyDr = 1u << 3;       // set, never tested
inline constexpr std::uint8_t kPartitionRepair = 1u << 4;  // never even set
}  // namespace sys_opt

namespace lsp_bit {
inline constexpr std::uint16_t kPartitionRepair = 1u << 7;
inline constexpr std::uint16_t kErrorMetric = 1u << 6;
inline constexpr std::uint16_t kExpenseMetric = 1u << 5;
inline constexpr std::uint16_t kDelayMetric = 1u << 4;
inline constexpr std::uint16_t kDefaultMetric = 1u << 3;
inline constexpr std::uint16_t kDatabaseOverload = 1u << 2;  // never set, never read
inline constexpr std::uint16_t kLevel2 = 1u << 1;
inline constexpr std::uint16_t kLevel1 = 1u << 0;
}  // namespace lsp_bit

// The bit field a generated router LSP carries, from the system type (spec 2.4). The bits
// describe the SYSTEM, not the LSP, so a level-1 LSP of a level-1-2 router carries both level
// bits and the default-metric bit.
constexpr std::uint16_t lsp_bits_of_system(Level system_type) {
    std::uint16_t bits = 0;
    if (has_level(system_type, Level::L1)) bits |= lsp_bit::kLevel1;
    if (has_level(system_type, Level::L2)) bits |= static_cast<std::uint16_t>(lsp_bit::kLevel2 | lsp_bit::kDefaultMetric);
    return bits;
}
// A pseudonode LSP carries the level bits WITHOUT the default-metric bit (spec 8.2 fact 4).
constexpr std::uint16_t psn_lsp_bits_of_system(Level system_type) {
    std::uint16_t bits = 0;
    if (has_level(system_type, Level::L1)) bits |= lsp_bit::kLevel1;
    if (has_level(system_type, Level::L2)) bits |= lsp_bit::kLevel2;
    return bits;
}

// ---- other architectural constants (spec 2.5) -------------------------------------------------
inline constexpr int kEqual = 0;
inline constexpr int kUnequal = 1;
inline constexpr int kRedistDisabled = -2;
inline constexpr std::size_t kSystemIdStrMaxLen = 32;  // hex characters
inline constexpr std::size_t kAreaIdStrMaxLen = 32;
inline constexpr std::size_t kLspIdStrMaxLen = 32;
inline constexpr std::size_t kNetStrMaxLen = 64;
inline constexpr std::int32_t kIntfIndexInvalid = -1;
inline constexpr std::size_t kMessageBuffSize = 257;
inline constexpr std::string_view kDefaultSysIdStr = "00.0000.0000.0000.0000.00";
inline constexpr double kDefaultStartTime = 10.0;  // seconds; also the floor on the configured one
inline constexpr double kWaitMultiplier = 1.5;
inline constexpr int kDefaultIdLen = -1;  // "compare over the SHORTER of the two ids" (spec 3.1)
inline constexpr std::uint64_t kPduHeaderLenBits = 64;  // size of the packet's `Header` field
inline constexpr std::size_t kTlvLspEntriesLen = 8;     // bytes per LSP entry, before the id length

// Per-PDU-type header lengths in bytes, assuming a zero-length system id (spec 2.5).
inline constexpr std::size_t kPduLanIihHeaderLen = 15;
inline constexpr std::size_t kPduP2PIihHeaderLen = 14;
inline constexpr std::size_t kPduP2PIshHeaderLen = 10;
inline constexpr std::size_t kPduLspHeaderLen = 21;
inline constexpr std::size_t kPduCsnpHeaderLen = 15;
inline constexpr std::size_t kPduPsnpHeaderLen = 11;  // declared, never used by the model (spec 9.2)

// The PSNP timer's fixed tick (spec 5.8) and the LSP-generation / route-calculation damping
// delays of spec 4.2.
inline constexpr double kPsnpTickSeconds = 1.0;
inline constexpr double kLspGenDelaySeconds = 0.1;
inline constexpr double kRteCalcDelaySeconds = 0.5;

// Defaults of spec 16 that the code needs as numbers.
inline constexpr std::size_t kDefaultSystemIdLen = 6;
inline constexpr std::size_t kDefaultMaxAreaAddrs = 3;
inline constexpr std::int64_t kDefaultAdminWeight = 115;
inline constexpr std::uint32_t kDefaultPriority = 64;
inline constexpr std::uint32_t kDefaultMetric = 10;
inline constexpr std::uint32_t kLoopbackMetric = 10;  // hard-coded in LSP generation (spec 13.3)
inline constexpr std::uint32_t kDefaultHelloMultiplier = 3;
inline constexpr double kDefaultHelloInterval = 10.0;
inline constexpr double kDefaultCsnpInterval = 10.0;
inline constexpr double kDefaultRetransmitInterval = 5.0;
inline constexpr double kDefaultSpfMinInterval = 5.0;
inline constexpr double kDefaultLspGenInterval = 5.0;
inline constexpr double kDefaultRedistMetric = 20.0;
inline constexpr int kLogLimitDefault = 25;
// The Holding Time field is 16 bits wide in ISO 10589. The reference model keeps it as an `int`
// in a structure it never serialises, so in the model it has no wire width at all; the 32-bit
// wire field is ours, and so is this bound. Clamping to the standard's width loses nothing a
// conforming IIH can express and bounds the arithmetic: without it a crafted IIH drives
// `SimTime::from_seconds` past int64 (signed overflow) and leaves the neighbour with no hold
// timer at all (spec 24.21).
inline constexpr std::uint32_t kMaxHoldingTime = 65535;
// `Timers.Retransmit Interval` is counted in whole seconds by a counter the model keeps in a
// 16-bit field, so a configured value is clamped to what that counter can reach (spec 5.8).
inline constexpr double kMaxRetransmitInterval = 65535.0;

// ---- trace keys (spec 20.4) -------------------------------------------------------------------
// `op_prg_odb_ltrace_active` is always false in our engine; the keys are kept so the same
// diagnostics can be switched on from the CLI.
enum class Trace : std::uint8_t {
    Isis,
    IntfFsm,
    Level1,
    Level2,
    LsDatabase,
    LsDatabaseDetail,
    Message,
    MessageDetail,
    NbrFsm,
    ProgFlow,
    RteCalc,
    RteTable,
    Start,
    System,
    Te,
    TeGraph,
    Timers,
    MtMessage,
    PduCsnp,
    PduPsnp,
    PduIih,
    PduLsp,
    Summary,
    GraphDebug,
    Djk,
    PerPrefixDistance,
};
std::string_view to_string(Trace t);

// ---- model, format and registry names --------------------------------------------------------
namespace name {
inline constexpr std::string_view kRootModel = "isis";
inline constexpr std::string_view kIntfModel = "isis_interface_fsm";
inline constexpr std::string_view kNbrModel = "isis_neighbor_fsm";
inline constexpr std::string_view kPduFormat = "isis_pdu";
inline constexpr std::string_view kPktRcvdIci = "isis_pkt_rcvd";
inline constexpr std::string_view kRegistryName = "isis";
}  // namespace name

}  // namespace netlab::isis
