#pragma once
// Partitioned conservative parallel simulation.
//
// Model: modules (processes/nodes) live in exactly one partition and exchange Messages.
// Each partition owns a Scheduler. Messages between partitions travel over declared links
// with a lookahead L(link) > 0; a send from time t must be delivered at >= t + L(link).
//
// Execution is YAWNS-style, null-message free: with Lmin the smallest cross-partition
// lookahead and Tmin the earliest pending event anywhere, every partition can safely run
// all events in [Tmin, Tmin + Lmin) independently, because anything another partition sends
// during that window lands at >= Tmin + Lmin. At the window barrier outboxes are merged into
// destination queues; queue order is the total EventKey (time, priority, source, seq), where
// seq is a per-source counter owned by the source's partition, so the merged order, and hence
// every result, is independent of thread count and OS scheduling.
//
// Threading contract for handlers: a handler runs on an arbitrary pool thread but never
// concurrently with another handler of the same partition; state shared between modules of
// *different* partitions must not be touched (communicate by messages only). Handlers must
// not throw.
#include <cstddef>
#include <expected>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

#include "netlab/kernel/event.hpp"
#include "netlab/kernel/scheduler.hpp"

namespace netlab::kernel {

class Simulation;
class Context;
struct Partition;

using Handler = std::function<void(Context&, const Message&)>;

// Passed to a handler; valid only for the duration of the call.
class Context {
public:
    ModuleId self() const { return self_; }
    PartitionId partition() const;
    SimTime now() const;

    // Deliver `msg` to this module after `delay` (>= 0). Cancellable.
    std::expected<EventHandle, Error> schedule_self(SimTime delay, Message msg, Priority prio = 0);
    // Deliver to module `to` after `delay`. Same partition: any delay >= 0, cancellable.
    // Other partition: needs a declared link self->to and delay >= its lookahead; the
    // returned handle is then invalid (cross-partition events cannot be cancelled).
    std::expected<EventHandle, Error> send(ModuleId to, SimTime delay, Message msg, Priority prio = 0);
    bool cancel(EventHandle h);  // only events of this partition

    // A context acting for module `other` of the SAME partition (nested invocation of that
    // module from inside this handler, without an event). Its sends carry `other` as source
    // and use `other`'s links. Nullopt if `other` is invalid or lives in another partition.
    std::optional<Context> rebind(ModuleId other) const;

private:
    friend struct Partition;
    Context(Partition& p, ModuleId self) : part_(&p), self_(self) {}
    Partition* part_;
    ModuleId self_;
};

struct Config {
    std::uint32_t partitions = 1;
    std::uint32_t threads = 1;  // total worker threads incl. the caller; results never depend on it
};

class Simulation {
public:
    explicit Simulation(Config cfg);
    ~Simulation();
    Simulation(const Simulation&) = delete;
    Simulation& operator=(const Simulation&) = delete;

    // Register a module in `partition`. Ids are dense in registration order.
    std::expected<ModuleId, Error> add_module(PartitionId partition, Handler handler);
    // Move a module to another partition. Only allowed while no events are pending anywhere
    // (Error::Running otherwise), since pending events are bound to their queue.
    // Re-validates all its links.
    std::expected<void, Error> reassign(ModuleId m, PartitionId partition);
    // Declare a directed link. Across partitions lookahead must be > 0 (a zero-lookahead
    // connection forces both ends into one partition). Within a partition any value >= 0.
    std::expected<void, Error> connect(ModuleId from, ModuleId to, SimTime lookahead);
    // Inject an event from outside (before/between runs). Any partition, any time >= now().
    std::expected<EventHandle, Error> post(ModuleId to, SimTime at, Message msg, Priority prio = 0);
    // Cancel an event returned by post() (between runs). True iff it was still pending.
    bool cancel(EventHandle h);

    std::expected<void, Error> run_until(SimTime t);  // runs every event with time <= t

    SimTime now() const { return now_; }
    std::uint64_t events_executed() const;
    std::uint32_t partitions() const;
    std::uint32_t threads() const;
    std::size_t module_count() const;
    PartitionId partition_of(ModuleId m) const;
    SimTime min_cross_lookahead() const;  // SimTime::max() if there are no cross-partition links
    std::uint64_t windows_executed() const { return windows_; }

private:
    friend class Context;
    friend struct Partition;
    struct Impl;
    std::unique_ptr<Impl> impl_;
    SimTime now_{};
    std::uint64_t windows_ = 0;
};

}  // namespace netlab::kernel
