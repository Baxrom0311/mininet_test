#pragma once
// Basic kernel vocabulary: ids, the total event-ordering key, handles, errors, messages.
#include <compare>
#include <cstdint>
#include <functional>
#include <memory>
#include <string_view>

#include "netlab/core/time.hpp"
#include "netlab/kernel/function.hpp"

namespace netlab::kernel {

using ModuleId = std::uint32_t;     // dense, assigned by Simulation::add_module (0,1,2,...)
using PartitionId = std::uint32_t;  // 0..partitions-1
using SourceId = std::uint32_t;     // the module that scheduled an event (ordering tie-break)
using Priority = std::int32_t;      // lower value runs first among events at the same time

inline constexpr SourceId kExternalSource = 0xFFFFFFFFu;  // events posted from outside the simulation

// Total order over all events in a simulation. (source, seq) is unique because every
// source draws seq from its own counter, owned by exactly one partition.
struct EventKey {
    SimTime time{};
    Priority priority = 0;
    SourceId source = 0;
    std::uint64_t seq = 0;
    constexpr auto operator<=>(const EventKey&) const = default;
};

// Set in EventHandle::owner for a handle to a cross-partition event. Such a handle is owned by
// the *sending* partition (owner & ~kRemoteHandleBit) and refers to its remote-event record, not
// to a queue slot; Scheduler::cancel/pending ignore it, Context/Simulation::cancel resolve it.
inline constexpr std::uint32_t kRemoteHandleBit = 0x80000000u;

// Handle to a scheduled event. Value-type; becomes stale once the event ran or was cancelled.
struct EventHandle {
    std::uint32_t slot = 0;
    std::uint32_t gen = 0;  // 0 == invalid
    std::uint32_t owner = 0;  // partition (queue) that owns the event; foreign handles are ignored
    constexpr bool valid() const { return gen != 0; }
    constexpr bool remote() const { return (owner & kRemoteHandleBit) != 0; }
    constexpr std::uint32_t owner_partition() const { return owner & ~kRemoteHandleBit; }
    constexpr bool operator==(const EventHandle&) const = default;
};

enum class Error {
    PastTime,            // event time earlier than the current simulation time
    NegativeDelay,
    InvalidModule,
    InvalidPartition,
    NegativeLookahead,
    ZeroLookahead,       // cross-partition link without lookahead (must share a partition)
    NoLink,              // cross-partition send without a declared link
    LookaheadViolation,  // cross-partition delay smaller than the link lookahead
    Running,             // structural change attempted while running
    TraceIo,             // event-trace file could not be created/written/read
    TraceFormat,         // event-trace file is not a valid trace (magic/version/size/crc)
};

std::string_view to_string(Error e);

// Kernel callbacks are move-only type-erased functions (see function.hpp): captures may be
// move-only (unique_ptr, moved Messages). Any std::function or lambda converts implicitly.
using Callable = Function<void()>;

// Payload of a delivered event. `from` is filled in by the kernel.
struct Message {
    ModuleId from = 0;
    std::uint32_t kind = 0;
    std::uint64_t a = 0;
    std::uint64_t b = 0;
    std::shared_ptr<const void> payload;  // optional, immutable once sent
};

}  // namespace netlab::kernel
