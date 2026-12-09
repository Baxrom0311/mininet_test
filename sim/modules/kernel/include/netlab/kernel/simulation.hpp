#pragma once
// Partitioned conservative parallel simulation.
//
// Model: modules (processes/nodes) live in exactly one partition and exchange Messages.
// Each partition owns a Scheduler. Messages between partitions travel over declared links
// with a lookahead L(link) > 0; a send from time t must be delivered at >= t + L(link).
//
// Execution is conservative and null-message free, one barrier per window. Let T(q) be the
// earliest event partition q will execute (its queue plus not-yet-merged messages addressed
// to it) and D(q,p) the smallest total lookahead of any non-empty chain of cross-partition
// links q -> ... -> p (D(p,p) is the shortest cycle through p). Then nothing can reach p before
//   B(p) = min over q of  T(q) + D(q,p)
// so every partition runs all its events in [T(p), B(p)) in parallel; at the barrier the
// caller recomputes T and B and starts the next window. The old single global bound
// Tmin + Lmin is a special case (D >= Lmin, T >= Tmin), so windows only got larger. Queue order
// is the total EventKey (time, priority, source, seq), where seq is a per-source counter owned
// by the source's partition, so the merged order, and hence every result, is independent of
// thread count, OS scheduling and (if the model does not look at it) the partitioning.
//
// Threading contract for handlers: a handler runs on an arbitrary pool thread but never
// concurrently with another handler of the same partition; state shared between modules of
// *different* partitions must not be touched (communicate by messages only). Handlers must
// not throw.
#include <cstddef>
#include <expected>
#include <memory>
#include <optional>
#include <vector>

#include "netlab/kernel/event.hpp"
#include "netlab/kernel/scheduler.hpp"
#include "netlab/kernel/trace.hpp"

namespace netlab::kernel {

class Simulation;
class Context;
struct Partition;

// Move-only (see function.hpp); lambdas and std::function convert implicitly.
using Handler = Function<void(Context&, const Message&)>;

// Passed to a handler; valid only for the duration of the call.
class Context {
public:
    ModuleId self() const { return self_; }
    PartitionId partition() const;
    SimTime now() const;

    // Deliver `msg` to this module after `delay` (>= 0). Cancellable.
    std::expected<EventHandle, Error> schedule_self(SimTime delay, Message msg, Priority prio = 0);
    // Deliver to module `to` after `delay`. Same partition: any delay >= 0, cancellable.
    // Other partition: needs a declared link self->to and delay >= its lookahead L. The returned
    // handle is a *remote* handle (EventHandle::remote()) owned by this partition. It can be
    // cancelled from this partition while now + D <= event time, where D is the partition distance
    // (<= L): a cancellation is itself subject to the lookahead. Later cancel()/pending() return
    // false, deterministically, and count in Simulation::late_cancels().
    std::expected<EventHandle, Error> send(ModuleId to, SimTime delay, Message msg, Priority prio = 0);
    bool cancel(EventHandle h);         // only events (or remote handles) of this partition
    bool pending(EventHandle h) const;  // true iff cancel(h) would succeed now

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
    // How many events a partition that sends across partitions may run in one window (0 = no
    // limit). Nothing can reach a partition with no inbound cross-partition chain, so its window
    // bound is the end of the run: without this budget such a partition - the source stage of any
    // feed-forward pipeline - executes the whole simulation in the first window, buffering every
    // message it will ever send (memory grows with the simulated time) and leaving its downstream
    // partitions nothing to do in parallel. Stopping a window early never changes results, only
    // how the work is cut into windows; the partition holding the earliest event always runs at
    // least one event, so progress is guaranteed. Default: generous enough that a window still
    // amortises the barrier by orders of magnitude.
    std::uint64_t max_events_per_window = 8192;
    // Apply the cross-partition cancellation rule to *every* send over a declared link, including
    // sends whose two modules happen to share a partition: such a send then also requires the link
    // (Error::NoLink otherwise) and delay >= its lookahead, and its handle can only be cancelled
    // while now + lookahead <= event time. Off, a model that cancels a remote timer later than
    // that gets a deterministic `false` across partitions but a successful cancel inside one
    // partition, so its results depend on the partitioning (see late_cancels()). On, the whole
    // model is partition-invariant by construction, at the cost of one record per link send.
    // Sends to oneself (schedule_self) are never restricted.
    bool strict_link_cancel = false;
    // Largest amount of simulation time by which a partition may run *ahead* of the earliest
    // event still unexecuted anywhere: every window is additionally capped at `Tmin + max_run_ahead`
    // (inclusive), on top of the lookahead bound B(p). SimTime::max() (the default) leaves the
    // run-ahead unbounded, i.e. only the lookahead bounds a window - that is what makes a
    // feed-forward source able to execute a whole run in the first window.
    //
    // A higher layer needs a finite value when a *global* decision taken at simulation time E by
    // one partition must take effect in every other partition (the process module's `op_sim_end`:
    // the run stops at E, so nothing with a time later than E may be delivered anywhere). With
    // this cap no partition has executed an event later than `E + max_run_ahead` when E becomes
    // known, which turns such a decision into a simulation-time fact instead of a race. Since the
    // value is a model constant and not derived from the partitioning, the outcome is the same for
    // every partition count. Cutting windows short never changes results (only how the work is
    // split), and progress is guaranteed because the partition holding Tmin always runs its events
    // at Tmin. Ignored for a single partition, where there is nothing to run ahead of.
    // Cost: with 0 only simultaneous events of different partitions run concurrently (the reference
    // simulator's parallel default); a value near the model's smallest link delay recovers windows
    // of the size the old global `Tmin + Lmin` rule gave.
    SimTime max_run_ahead = SimTime::max();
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
    // Links of a module are kept sorted by destination (O(log n) lookup in send()).
    std::expected<void, Error> connect(ModuleId from, ModuleId to, SimTime lookahead);
    // Inject an event from outside (before/between runs). Any partition, any time >= now().
    std::expected<EventHandle, Error> post(ModuleId to, SimTime at, Message msg, Priority prio = 0);
    // Cancel an event returned by post() or a handle kept from a handler (between runs).
    // True iff it was still pending (remote handles: and now + D <= event time, D = partition
    // distance, evaluated against the links as they stand now). pending() answers the same
    // question without cancelling. Both return false while running.
    bool cancel(EventHandle h);
    bool pending(EventHandle h) const;

    // Runs every event with time <= t, then now() == t. t == SimTime::max() runs every event
    // with time < max (an event at exactly SimTime::max() means "never" and is unreachable).
    std::expected<void, Error> run_until(SimTime t);
    // Runs until no (reachable) event is left anywhere. now() ends at the time of the last
    // executed event (unchanged if nothing ran) and is returned. A model that keeps rearming
    // timers never completes; use run_until for such models.
    std::expected<SimTime, Error> run_to_completion();

    // Event trace (trace.hpp). Enable between runs; hashing is always on once enabled, the file
    // is written when cfg.file is non-empty. close_trace() finishes the file (also done by the
    // destructor) and returns its i/o status. The hash is 0 while no trace is enabled.
    std::expected<void, Error> set_trace(TraceConfig cfg);
    std::expected<void, Error> close_trace();
    std::uint64_t trace_hash() const;
    std::uint64_t trace_events() const { return trace_events_; }  // traced (executed, in window) events
    bool trace_enabled() const;

    SimTime now() const { return now_; }
    std::uint64_t events_executed() const;
    std::uint32_t partitions() const;
    std::uint32_t threads() const;            // Config::threads, i.e. the requested count
    // Worker threads that actually exist, including the caller: a partition is never worked on by
    // more than one thread, so this is min(Config::threads, Config::partitions). Results never
    // depend on it; reporting it is how a caller can tell what its request turned into.
    std::uint32_t effective_threads() const;
    std::size_t module_count() const;
    PartitionId partition_of(ModuleId m) const;
    SimTime min_cross_lookahead() const;  // SimTime::max() if there are no cross-partition links
    SimTime max_run_ahead() const;        // Config::max_run_ahead as it is in force
    // Largest event time any partition has executed so far minus the earliest event time still
    // unexecuted anywhere, measured at the last window boundary: 0 while every partition walks the
    // global time line in lockstep, <= Config::max_run_ahead whenever that cap is finite.
    SimTime observed_run_ahead() const;
    // Smallest total lookahead of a non-empty chain of cross-partition links from `from` to `to`
    // (for from == to: the shortest cycle). SimTime::max() if unreachable.
    SimTime partition_distance(PartitionId from, PartitionId to) const;
    std::uint64_t windows_executed() const { return windows_; }
    std::uint64_t remote_cancels() const;          // cross-partition cancellations performed
    std::uint64_t remote_cancel_failures() const;  // anti-messages that found no pending event (kernel bug if > 0)
    // Cancellations refused for coming too late (now + D > event time, or now + L in strict mode).
    // A model whose results must not depend on the partitioning can assert this stays 0: every
    // refusal here is a cancellation that would have succeeded without the rule, i.e. with both
    // modules in one partition and strict_link_cancel off.
    std::uint64_t late_cancels() const;
    // Diagnostics for the cross-partition bookkeeping; both must stay O(events in flight),
    // independently of how long the simulation runs.
    std::size_t remote_batches_live() const;   // batches of handed-over events still referenced
    std::size_t remote_records_live() const;   // outstanding remote handles
    // High-water mark of events buffered in one outbox (sender, destination, window) since
    // construction. Must not grow with the length of the run; Config::max_events_per_window and
    // the model's per-event fan-out bound it.
    std::size_t max_outbox_events() const;

private:
    friend class Context;
    friend struct Partition;
    struct Impl;
    std::unique_ptr<Impl> impl_;
    SimTime now_{};
    std::uint64_t windows_ = 0;
    std::uint64_t trace_events_ = 0;
    std::expected<void, Error> run_loop(SimTime bound, bool to_completion);
};

}  // namespace netlab::kernel
