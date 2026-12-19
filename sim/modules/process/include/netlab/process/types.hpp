#pragma once
// Vocabulary of the process-model engine: object ids, interrupt types, handles, errors.
#include <compare>
#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <string_view>
#include <variant>

#include "netlab/core/time.hpp"
#include "netlab/kernel/event.hpp"

namespace netlab::process {

// Every topology object (network, node, module, stream, statwire, subqueue, compound attribute
// row) has a dense ObjId assigned in creation order by Network. Processes are addressed by
// ProHandle, not ObjId.
using ObjId = std::uint32_t;
inline constexpr ObjId kInvalidObjId = 0xFFFFFFFFu;

// Object types. The first group is what this module creates; the rest exist so that a ported
// model can name the topology objects the real kernel knows (its own name list has
// OPC_OBJTYPE_NODE_FIX/MOB/SAT, SUBNET_*, LKSIMP/LKDUP/LKBUS/LKTAP, PTTX/PTRX/PTTXCH/PTRXCH,
// RATX/RARX/RATXCH/RARXCH, BUTX/BURX/BUTXCH/BURXCH, ANT, COMP, PATH, DEMAND_FLOW/CONN, WDOMAIN;
// the model library writes NDFIX for NODE_FIX). Nothing creates them yet.
enum class ObjType : std::uint8_t {
    Invalid = 0,
    Network,  // our addition: the top-level object (the kernel has no OPC_OBJTYPE_NETWORK)
    Node,     // NODE_FIX / NDFIX
    Processor,
    Queue,
    Stream,
    Statwire,
    Subqueue,
    Generic,  // compound attribute / row
    NodeMobile,
    NodeSat,
    SubnetFix,
    SubnetMobile,
    SubnetSat,
    LinkSimplex,
    LinkDuplex,
    LinkBus,
    LinkTap,
    PtTx,
    PtRx,
    PtTxCh,
    PtRxCh,
    RaTx,
    RaRx,
    RaTxCh,
    RaRxCh,
    BusTx,
    BusRx,
    BusTxCh,
    BusRxCh,
    Antenna,
    Compound,
    Path,
    DemandFlow,
    DemandConn,
    WDomain,
};
std::string_view to_string(ObjType t);

enum class IntrptType : std::uint8_t {
    Invalid = 0,
    BeginSim,
    EndSim,
    Stream,
    Self,
    Remote,
    Process,
    Stat,
    Access,
    Fail,
    Recover,
    Regular,
    Procedure,
    Mcast,
};
std::string_view to_string(IntrptType t);

// How a process was entered: a scheduled interrupt (indirect) or op_pro_invoke (direct).
enum class InvokeMode : std::uint8_t { Indirect = 0, Direct = 1, Error = 2 };

enum class KpError {
    Unimplemented,   // declared KP without an implementation yet
    NoContext,       // KP called outside a process invocation
    InvalidArgument,
    InvalidObject,
    InvalidStream,
    EmptyStream,
    InvalidSubqueue,
    QueueFull,
    InvalidHandle,
    InvalidProcess,
    InvalidStat,
    InvalidFormat,
    NotFound,
    TypeMismatch,
    Kernel,          // kernel refused (past time, no link, lookahead...)
    CrossPartition,  // forced/nested delivery needs a shared partition
    WrongInterrupt,  // e.g. op_intrpt_strm on a non-stream interrupt
    SimEnded,        // op_sim_end was called earlier
    FsmError,        // the target FSM reported an error
    Running,         // structural change while the simulation runs
    Duplicate,
    Disabled,        // module disabled after an error
    Reentrant,       // the target process is already executing (nested invocation refused)
};
std::string_view to_string(KpError e);

template <class T>
using KpResult = std::expected<T, KpError>;
using KpStatus = std::expected<void, KpError>;
inline std::unexpected<KpError> kp_fail(KpError e) { return std::unexpected(e); }

struct ProHandle {
    ObjId module = kInvalidObjId;
    std::uint32_t slot = 0;
    std::uint32_t gen = 0;  // 0 == invalid
    constexpr bool valid() const { return gen != 0; }
    constexpr bool operator==(const ProHandle&) const = default;
    constexpr auto operator<=>(const ProHandle&) const = default;
};
using ProId = std::int64_t;  // (module << 20) | slot ; unique in a network
inline constexpr ProId kInvalidProId = -1;

// Handle of a scheduled interrupt. `id` is a per-module counter (deterministic), 0 == invalid.
struct Evhandle {
    kernel::EventHandle handle{};
    SimTime time{};
    int code = 0;
    IntrptType type = IntrptType::Invalid;
    ObjId module = kInvalidObjId;  // module that scheduled it (owns the pending-set entry)
    std::uint64_t id = 0;
    // The event was handed to another partition: the kernel owns it, so op_ev_pending/op_ev_cancel
    // go through the kernel's remote-handle table and obey the cancellation lookahead.
    bool cross_partition = false;
    constexpr bool valid() const { return id != 0; }
    constexpr bool operator==(const Evhandle& o) const { return id == o.id && module == o.module; }
};

struct Stathandle {
    ObjId module = kInvalidObjId;
    std::uint32_t index = 0;
    std::uint32_t gen = 0;  // 0 == invalid
    constexpr bool valid() const { return gen != 0; }
    constexpr bool operator==(const Stathandle&) const = default;
};
enum class StatScope : std::uint8_t { Local, Global };
inline constexpr int kStatIndexNone = -1;
// "Any index", for a lookup that should not filter on the dimension index at all. It must differ
// from `kStatIndexNone`, which is a real index -- the one an undimensioned statistic carries -- so
// a lookup cannot use that to mean both "the undimensioned series" and "every series".
inline constexpr int kAnyStatIndex = -2;

// Queue positions: negative values are symbolic, non-negative values are explicit indices.
enum class QPos : std::int32_t { Head = -1, Tail = -2, Prio = -3 };
enum class QIns : std::uint8_t { Ok, Fail };
enum class QStat : std::uint8_t {
    PkSize,
    BitSize,
    PkSizeMax,
    BitSizeMax,
    PkSizeAvg,
    BitSizeAvg,
    Overflows,
    Underflows,
    Delay,
    DelayMax,
    FreePkSize,
    FreeBitSize,
    Util,
    PkInserted,
    PkRemoved,
    BitsInserted,
    BitsRemoved,
};
std::string_view to_string(QStat s);

// `failure intrpts` / `recovery intrpts` module attribute: the inherited default is disabled;
// the standard library also uses "local only" (own node/module only) and "network wide"
// (every failing object of the network).
enum class FailMode : std::uint8_t { Disabled, LocalOnly, NetworkWide };
std::string_view to_string(FailMode m);             // "disabled" / "local only" / "network wide"
std::optional<FailMode> fail_mode_from(std::string_view s);

enum class Compcode : std::uint8_t { Success, Failure };
enum class TopoAssoc : std::uint8_t { In, Out, Through };
enum class IntrptMethod : std::uint8_t { Scheduled, Forced };
enum class ModuleKind : std::uint8_t { Processor, Queue };
enum class SimErrorKind : std::uint8_t { Abort, Warning, Recover, Diagnostic };

// OPNET's double sentinels. Verified in the shipped files: the `intrpt interval` attribute's
// "disabled" default is the double -1e100 in 352 of 353 process models, a subqueue's "unlimited"
// `pk capacity` / `bit capacity` default is +1e100, and routing models define their own
// infinity as the literal 1E100. Attribute and statistic values use them instead of the IEEE
// infinities.
inline constexpr double kInfiniteDouble = 1e100;
inline constexpr double kDisabledDouble = -1e100;  // also "no value" / invalid
// An attribute double that means "unlimited" maps onto Subqueue::kInfinite.
std::uint64_t capacity_from_attr(double v);

// Attribute value. ObjId values point at compound attribute objects.
using AttrValue = std::variant<std::int64_t, double, std::string, ObjId>;

struct Sample {
    SimTime time;
    double value;
    constexpr bool operator==(const Sample&) const = default;
};

}  // namespace netlab::process
