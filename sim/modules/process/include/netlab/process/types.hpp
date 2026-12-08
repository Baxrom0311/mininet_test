#pragma once
// Vocabulary of the process module: object ids, process/event handles, OPNET-compatible
// enumerations (values are public API constants), errors.
#include <compare>
#include <cstdint>
#include <expected>
#include <limits>
#include <string>
#include <string_view>

#include "netlab/core/time.hpp"
#include "netlab/kernel/event.hpp"

namespace netlab::process {

using Objid = std::int32_t;  // object id; the network is 0, OPC_OBJID_INVALID is -1
inline constexpr Objid kObjidInvalid = -1;

enum class Errc {
    invalid_argument,
    invalid_object,
    invalid_process,
    invalid_handle,
    not_connected,       // stream / statwire index has no connection
    out_of_range,        // position / index out of range, queue empty
    capacity_exceeded,   // subqueue full
    past_time,           // scheduling before now
    no_context,          // kernel procedure called outside a process invocation
    partition,           // destination lives in another partition (needs a link)
    transition,          // FSM transition error (none / ambiguous)
    livelock,
    unimplemented,       // declared for coverage; not implemented yet
    kernel,              // wrapped kernel error
    io,
};

struct Error {
    Errc code = Errc::invalid_argument;
    std::string message;
};

template <class T>
using Result = std::expected<T, Error>;
using Status = std::expected<void, Error>;

inline std::unexpected<Error> fail(Errc c, std::string m) { return std::unexpected<Error>(Error{c, std::move(m)}); }
inline std::unexpected<Error> unimplemented(std::string_view kp) {
    return fail(Errc::unimplemented, std::string(kp) + ": not implemented");
}
std::string_view to_string(Errc e);

// Interrupt types; numeric values match the reference public constants.
enum class IntrptType : int {
    Recover = 0,
    Fail = 1,
    Procedure = 2,
    Self = 3,
    Strm = 4,
    Regular = 5,
    Stat = 6,
    Remote = 7,
    Begsim = 8,
    Endsim = 9,
    Access = 11,
    Mcast = 12,
    Process = 13,
    Invalid = -1,
};
std::string_view to_string(IntrptType t);

enum class IntrptMethod : int { Forced = 0, Scheduled = 1, Quiet = 2, Default = 3 };

// Object types (subset of the reference enumeration that this module creates).
enum class ObjType : int {
    SubnetFix = 0,
    NodeFix = 3,
    Proc = 13,
    Queue = 14,
    Strm = 24,
    Statwire = 25,
    Subq = 26,
    Invalid = -1,
};
std::string_view to_string(ObjType t);

enum class StatScope : int { Local = 0, Global = 1 };

// Queue positions and results.
inline constexpr int kQposTail = -1;
inline constexpr int kQposHead = -2;
inline constexpr int kQposPrio = -3;
enum class QInsResult : int { Ok = 0, Fail = 1, PkError = 2, SelError = 3 };
// Queue statistic flags.
inline constexpr int kQstatPksize = 0;
inline constexpr int kQstatInPksize = 1;
inline constexpr int kQstatFreePksize = 2;
inline constexpr int kQstatBitsize = 3;
inline constexpr int kQstatInBitsize = 4;
inline constexpr int kQstatFreeBitsize = 5;
inline constexpr int kQstatDelay = 6;
inline constexpr int kQstatOverflows = 7;
// Subqueue selection flags (max/min of a statistic across subqueues).
inline constexpr int kQselMaxPksize = -1;
inline constexpr int kQselMinPksize = -2;
inline constexpr int kQselMaxInPksize = -5;
inline constexpr int kQselMinInPksize = -6;
inline constexpr int kQselMaxDelay = -7;
inline constexpr int kQselMinDelay = -8;
inline constexpr int kQselMaxBitsize = -11;
inline constexpr int kQselMinBitsize = -12;
inline constexpr int kQselMaxInBitsize = -15;
inline constexpr int kQselMinInBitsize = -16;
inline constexpr int kQselMaxOverflows = -17;
inline constexpr int kQselMinOverflows = -18;
inline constexpr int kQselMaxFreePksize = -19;
inline constexpr int kQselMinFreePksize = -20;
inline constexpr int kQselMaxFreeBitsize = -23;
inline constexpr int kQselMinFreeBitsize = -24;
inline constexpr double kPrioNotSet = -std::numeric_limits<double>::infinity();

// List positions.
inline constexpr int kListposTail = -1;
inline constexpr int kListposHead = -2;

// Stream wildcard / types; port types for interrupt registration.
inline constexpr int kStrmAll = -1;
inline constexpr int kStrmIn = 0;
inline constexpr int kStrmOut = 1;
inline constexpr int kPortTypeStrm = 0;
inline constexpr int kPortTypeStat = 1;

// Topology association directions.
inline constexpr int kTopoAssocIn = 0;
inline constexpr int kTopoAssocOut = 1;

// Process invocation modes.
enum class InvMode : int { Error = -1, Direct = 0, Indirect = 1 };
inline constexpr int kProDestroyKeepEvents = 1;

// Handle to a process: (module object id, per-module process id). Value type.
struct Prohandle {
    Objid module = kObjidInvalid;
    std::int32_t id = -1;
    constexpr bool valid() const { return module >= 0 && id >= 0; }
    constexpr auto operator<=>(const Prohandle&) const = default;
};

// Handle to a scheduled interrupt. Stale after it ran or was cancelled.
struct Evhandle {
    kernel::EventHandle h{};
    SimTime time{};
    IntrptType type = IntrptType::Invalid;
    int code = 0;
    Objid dst = kObjidInvalid;
    Objid src = kObjidInvalid;
    bool cancellable = false;  // same-partition events only
    constexpr bool valid() const { return type != IntrptType::Invalid; }
};

// Handle to a registered statistic.
struct Stathandle {
    Objid module = kObjidInvalid;
    std::int32_t index = -1;  // index into the module's registered statistics
    constexpr bool valid() const { return module >= 0 && index >= 0; }
};

}  // namespace netlab::process
