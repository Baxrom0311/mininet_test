# kernel: DES kernel design note

Library `netlab_kernel`, namespace `netlab::kernel`. Public headers: `event.hpp`, `scheduler.hpp`, `simulation.hpp`.

## Ordering
Every event has the key `(time, priority, source, seq)`; lower runs first. `source` is the module that scheduled
the event (`kExternalSource` for `Simulation::post`), and `seq` comes from a per-source counter that only the
source's partition touches. `(source, seq)` is therefore unique and the order is total, independent of
insertion order, thread count and OS scheduling. A zero-delay event scheduled from a handler is ordered by
key like any other (it may run before other already-queued events of the same instant if its key is smaller).

## Queue
`Scheduler` = array binary min-heap (`std::push_heap`) over `Entry{key, slot, gen}` plus a slot table that
holds the callable. Chosen over a pairing heap for contiguous memory and no per-event allocation; since keys are
unique the pop order is the key order, not an artefact of heap shape. Cancellation is lazy: the handle
`{slot, gen}` is checked, the callable is dropped immediately, and the heap entry is discarded when it surfaces;
generations make stale handles harmless after slot reuse. Handles go stale as soon as the event starts running.

## Parallel execution (YAWNS-style, null-message free)
* `Simulation({partitions, threads})`; modules are added to a partition and registered with a `Handler`.
* `connect(from, to, lookahead)` declares a directed link. Across partitions the lookahead must be > 0
  (`Error::ZeroLookahead` otherwise: such modules must share a partition); `reassign` re-validates.
* `Context::send` across partitions requires a declared link and `delay >= lookahead`; the event goes into the
  sender partition's outbox for the destination partition. Cross-partition events are not cancellable.
* Loop: `Tmin` = earliest pending event; `Lmin` = smallest cross-partition lookahead; every partition runs all
  events in `[Tmin, min(Tmin+Lmin, t_end+1ps))` in parallel (static safety: remote sends land at `>= Tmin+Lmin`);
  barrier; each destination merges outboxes into its heap (parallel, barrier); repeat. Idle time is skipped
  because `Tmin` is recomputed per window. With no cross links the whole run is a single window.
* `WorkerPool`: persistent threads + caller, dynamic claiming of partition indices, mutex/condvar barrier.
  Results never depend on the task-to-thread mapping.

## Determinism guarantees / caveats
* Same model + same inputs => bit-identical traces for any thread count. Additionally, because the key is
  global and per-source sequence numbers do not depend on partitioning, per-module event order is also
  independent of the partition assignment (tested 1/2/3/5/12 partitions) provided the model itself does not
  depend on partition placement (e.g. link lookaheads are not changed by placement).
* Handlers run on arbitrary pool threads but never concurrently within one partition; modules of different
  partitions must interact only through messages. Handlers must not throw.
* `Simulation::run_until(SimTime::max())` runs everything strictly before max.

## Tests (`netlab_kernel_tests`) and benchmark
Ordering/tie-break, cancellation, stale handles, randomized scheduler-vs-reference, lookahead/zero-lookahead
validation, cross-partition delivery, ring workload hash equality for 1/2/4/8 threads and 50 repeats, partition
invariance, 512-module stress, and M/M/1 (L, W, utilisation, throughput, Little's law; independent replications,
tolerance 4 empirical standard errors plus an absolute backstop, fixed seeds). `netlab_kernel_bench` prints
events/sec for 1..8 threads (build with `-DCMAKE_BUILD_TYPE=Release -DNETLAB_SANITIZE=OFF`). Clean under
`-DNETLAB_SANITIZE=OFF -DNETLAB_TSAN=ON`.

## Known limitations
* `Callable`/`Handler` are `std::function` (Apple libc++ here lacks `std::move_only_function`), so captured state
  must be copyable; `Message::payload` is a `shared_ptr<const void>`.
* Two barriers per window; very small lookahead relative to event density makes windows tiny and sync-bound.
* A single global `Lmin` is used for all partitions (no per-pair lookahead windows).
