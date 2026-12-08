#pragma once
// Partitioned conservative parallel simulation.
//
// Model: modules (processes/nodes) live in exactly one partition and exchange Messages.
// Each partition owns a Scheduler. Messages between partitions travel over declared links
// with a lookahead L(link) > 0; a send from time t must be delivered at >= t + L(link).
//
// Execution is window-based and null-message free. Between windows the kernel knows every
// partition's earliest pending event E_p (its queue plus not-yet-merged inbox). The earliest
// time A_q at which partition q can execute anything in the window is the fixpoint
//   A_q = min(E_q, min over cross links r->q of (A_r + L(r,q)))   (a shortest-path relaxation),
// and partition p may safely run every event with time < B_p = min over cross links q->p of
// (A_q + L(q,p)) because anything q sends during the window lands at >= A_q + L(q,p). Each
// window is one parallel phase per partition (merge the inbox written in the previous window,
// then run to B_p) followed by one barrier. Queue order is the total EventKey (time, priority,
// source, seq), seq being a per-source counter owned by the source's partition, so the merged
// order, and hence every result, is independent of thread count and OS scheduling.
//
// Threading contract for handlers: a handler runs on an arbitrary pool thread but never
// concurrently with another handler of the same partition; state shared between modules of
// *different* partitions must not be touched (communicate by messages only). Handlers must
// not throw.
//
// SimTime::max() is "never": an event scheduled at exactly max() stays pending (cancellable)
// and is never executed; run_until(SimTime::max()) and run_to_completion() run everything else.
#include <cstddef>
#include <expected>
#include <memory>
#include <vector>

#include "netlab/kernel/event.hpp"
#include "netlab/kernel/function.hpp"
#include "netlab/kernel/scheduler.hpp"
#include "netlab/kernel/trace.hpp"

namespace netlab::kernel {

class Simulation;
class Context;
struct Partition;

// Move-only: handlers may own unique_ptr state. Copyable callables keep working unchanged.
using Handler = MoveOnlyFunction<void(Context&, const Message&)>;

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
    // returned handle is then invalid (use send_cancellable for a cancellable remote event).
    std::expected<EventHandle, Error> send(ModuleId to, SimTime delay, Message msg, Priority prio = 0);
    // Like send, but a cross-partition event also gets a handle (EventHandle::remote()). Such an
    // event is cancellable from this partition while now() + L(link) <= its delivery time, i.e.
    // the cancellation travels over the same link with the same lookahead; later attempts return
    // false deterministically. Costs one bookkeeping record per outstanding remote event.
    std::expected<EventHandle, Error> send_cancellable(ModuleId to, SimTime delay, Message msg, Priority prio = 0);
    // True iff the event was pending and is now cancelled. Local handles: any pending event of
    // this partition. Remote handles: only those obtained by this partition, within the lookahead.
    bool cancel(EventHandle h);
    // Local handle: event is scheduled and not cancelled. Remote handle: still cancellable from here.
    bool pending(EventHandle h) const;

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
    // Declaring an existing link again replaces its lookahead.
    std::expected<void, Error> connect(ModuleId from, ModuleId to, SimTime lookahead);
    // Inject an event from outside (before/between runs). Any partition, any time >= now().
    std::expected<EventHandle, Error> post(ModuleId to, SimTime at, Message msg, Priority prio = 0);
    // Cancel an event between runs: one returned by post(), or any handle a handler stored
    // (remote handles obey the lookahead rule relative to now()). True iff it was still pending.
    bool cancel(EventHandle h);
    bool pending(EventHandle h) const;  // same meaning as Context::pending, between runs

    std::expected<void, Error> run_until(SimTime t);  // runs every event with time <= t; now() == t afterwards
    // Runs until no executable event remains (events at SimTime::max() are "never" and stay
    // pending). now() becomes the time of the last executed event (unchanged if none ran), which
    // is also returned; like the reference simulator, an empty event list ends the run early.
    std::expected<SimTime, Error> run_to_completion();

    SimTime now() const { return now_; }
    std::uint64_t events_executed() const;
    std::size_t pending_events() const;  // executable events waiting in all queues (max() ones included)
    std::uint32_t partitions() const;
    std::uint32_t threads() const;
    std::size_t module_count() const;
    PartitionId partition_of(ModuleId m) const;
    SimTime min_cross_lookahead() const;  // SimTime::max() if there are no cross-partition links
    std::uint64_t windows_executed() const { return windows_; }

    // Deterministic event trace (see trace.hpp). Off by default; enabling allocates a fresh trace.
    // Not allowed while running. The trace outlives nothing: it is owned by the Simulation.
    std::expected<void, Error> enable_trace(TraceOptions opts = {});
    void disable_trace();
    const EventTrace* trace() const;  // nullptr when disabled

private:
    friend class Context;
    friend struct Partition;
    struct Impl;
    std::expected<void, Error> run_windows(SimTime bound);
    std::unique_ptr<Impl> impl_;
    SimTime now_{};
    std::uint64_t windows_ = 0;
};

}  // namespace netlab::kernel
