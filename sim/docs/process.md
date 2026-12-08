# process: process-model engine and Kernel-Procedure compatibility layer

Library `netlab_process`, namespace `netlab::process`. Depends on `core`, `kernel`, `packet`, `rng`, `results`
(public headers only). Public headers: `types.hpp`, `fsm.hpp`, `process.hpp`, `subqueue.hpp`, `attributes.hpp`,
`topology.hpp`, `stats.hpp`, `sim.hpp`, `kp.hpp`, `kp_catalog.hpp`.

This document is a behaviour specification written from a read-only study of the reference OPNET Modeler 14.5
installation (process models under `std/base` such as the FIFO/LIFO/priority queue processes, the generated code of
the traffic sink, the system constant headers, the node models of a hub, and a frequency count of every kernel
procedure used by the standard library). It records *what* the reference does, in my own words; no text, code or
model file from the reference is reproduced here or in the implementation. Items marked **(assumption)** could not
be verified on the install and were decided by me.

## 1. What a process model is

A process model is a finite state machine plus C-like code blocks. The model file stores, in this order:

1. **Process attributes** (with defaults): `begsim intrpt` (enabled), `endsim intrpt` (disabled), `failure intrpts`
   (disabled), `recovery intrpts` (disabled), `intrpt interval` (disabled), `priority` (0), `super priority`
   (disabled), `subqueue` (compound: `count`, `list`; queue modules only) plus any model-specific attributes
   (e.g. a FIFO queue's `service_rate`, units bits/sec, default 9600).
2. **State variables** (persist for the process lifetime), **temporary variables** (live for one invocation only),
   a **header block** (macros such as `ARRIVAL` = "interrupt type is stream") and a **function block**.
3. **States**: name, canvas position, enter-executive lines, exit-executive lines, a forced/unforced flag and an
   initial-state marker.
4. **Transitions**: name (`tr_N`), source and destination state, condition text (empty = unconditional, the word
   `default` = default transition), executive text, line geometry.
5. Free-text documentation (general description, ICI interfaces, packet formats, statistic wires, process registry,
   restrictions).

In this implementation the FSM is **data**: `FsmTable` holds states and transitions as vectors (declaration order is
preserved and significant); a `Process` subclass holds the state variables as members, and conditions / executives
are member functions bound by name through `FsmBuilder<Derived>`. `FsmTable::to_json()` emits the table as JSON
(hand-written minimal encoder, no third-party dependency) for a future diagram UI.

## 2. Invocation semantics (observable behaviour)

The generated code of the reference compiles the FSM into a `switch` over a *block number*: state `i` has an enter
block `2i` and an exit block `2i+1`; the process remembers the block to resume at. Observed rules:

* A process is only ever executed because of an **interrupt** (or a direct invocation by another process, section 4).
* **First invocation**: the process starts in the enter block of the initial state.
* **Enter executives** of a state run on entry. For an **unforced** state the process then blocks and returns to
  the kernel (its resume point is the exit block). For a **forced** state the exit executives run immediately and a
  transition is taken without returning to the kernel.
* On the next interrupt the process resumes in the **exit executives** of the unforced state it blocked in, then
  evaluates transitions.
* **Transition evaluation**: every outgoing transition's condition is evaluated, in declaration order, counting how
  many are true. The `default` transition counts as true only when no other condition is true. If the count is
  not exactly one the simulation aborts with a transition error ("no transition" / "ambiguous transitions") naming
  the state. The transition executive runs, then the destination state's enter block.
* **Livelock guard**: each state entry decrements a per-invocation budget; exhausting it aborts (a loop of forced
  states). The reference uses an internal counter; our budget is 100000 entries per invocation **(assumption on
  the number)**.
* The work of a typical model happens in the exit executives of unforced states (e.g. the traffic sink's only state
  is empty on enter and does all the accounting on exit, after the arrival interrupt).

## 3. Interrupts

Interrupt type values (from the system header; the enumerator values are public API):

| type | value | meaning |
|---|---|---|
| RECOVER | 0 | node/link recovered (if `recovery intrpts` enabled) |
| FAIL | 1 | node/link failed (if `failure intrpts` enabled) |
| PROCEDURE | 2 | callback scheduled with `op_intrpt_schedule_call` |
| SELF | 3 | timer the process scheduled for itself |
| STRM | 4 | a packet arrived on an input stream |
| REGULAR | 5 | periodic, every `intrpt interval` |
| STAT | 6 | a statistic wire triggered |
| REMOTE | 7 | another module scheduled an interrupt for this module |
| BEGSIM | 8 | first invocation at time 0 (if `begsim intrpt` enabled) |
| ENDSIM | 9 | end of simulation (if `endsim intrpt` enabled) |
| ACCESS | 11 | a downstream module asked for a packet (`op_strm_access`) |
| MCAST | 12 | multicast interrupt (`op_intrpt_schedule_mcast_global`) |
| PROCESS | 13 | interrupt addressed to a specific (child) process |

Values 10 and 14..19 (external-system / radio stage interrupts) are reserved and not generated here.

Every interrupt carries: type, integer **code** (0 unless given), the **stream index** (STRM/ACCESS), the
**statistic index** (STAT), the **source object id** (module that scheduled it, or the node for FAIL/RECOVER),
an optional **ICI** and, for PROCESS interrupts, the target process. `op_intrpt_*` decode the current interrupt.

**Interrupt methods**: `forced` (0) executes the destination immediately, nested inside the current event, before
the caller continues; `scheduled` (1) creates an event at `now + delay`; `quiet` (2) delivers a packet to the input
stream without any interrupt. Packet streams and statistic wires have a `delay` attribute (default 0) and an
`intrpt method` attribute (default scheduled); `op_pk_send` follows the stream's method, `op_pk_send_forced`,
`op_pk_send_quiet` and `op_pk_send_delayed` override it. A forced send over a stream with a non-zero delay behaves
as scheduled **(assumption)**.

**Ordering at equal time**: the module attribute `priority` (default 0) orders same-time events, higher first;
`super priority` (toggle) places a module's events before all non-super ones. Ties keep scheduling order. Our
mapping to the kernel key `(time, priority, source, seq)` is `kernel_priority = -priority` (and `-2^30 - priority`
for super priority), so the kernel's total order reproduces this. BEGSIM interrupts are delivered at time 0 in
module order; ENDSIM interrupts are delivered after the last event at the end time, in module order.

**Routing inside a module**: interrupts go to the module's root process unless the root registered another process
for an interrupt type (`op_intrpt_type_register`) or for a port (`op_intrpt_port_register`, port type 0 = stream,
1 = statistic wire). PROCESS interrupts always go to their target process. An interrupt whose target process no
longer exists is dropped.

**Scheduling in the past** aborts the simulation with an error (the reference treats it as a fatal error).

## 4. Processes: root, children, memory, RNG

* Each processor or queue module has exactly one **root process**, created from the module's `process model`.
* `op_pro_create(model, parmem)` creates a **child process** of the calling process in the same module. It is not
  executed until invoked. `op_pro_invoke(handle, argmem)` runs it synchronously (invocation mode DIRECT); the child
  sees the invoker's current interrupt, reads `argmem` with `op_pro_argmem_access` and its parent's memory with
  `op_pro_parmem_access`. Interrupts delivered by the kernel are mode INDIRECT. `op_pro_invoker(h, &mode)` tells
  a process who invoked it.
* `op_pro_destroy(h)` deletes a process and cancels the events it scheduled (unless `KEEP_EVENTS`). Destroying
  the running process defers deletion until its invocation returns.
* **Process handle** = (module, process id). Process ids are per module, 0 for the root, then 1, 2, ... in
  creation order within that module.
* **Module memory**: `op_pro_modmem_install/access` share one pointer between all processes of a module.
* **Process registry**: `op_pro_tag_set` stores a tag; `ProcessRegistry` stores named attributes per process for
  discovery (`discover(name, value)` returns handles in (module, process id) order).
* **RNG**: each process owns an `rng::Rng(seed, stream = (node_id << 32) | module_index, substream = process id)`.
  Streams therefore depend only on the model structure, never on creation order across modules or on threads.

## 5. Packet streams, statistic wires, subqueues

* A **packet stream** connects output stream index `src stream` of one module to input index `dest stream` of
  another module in the same node. Delivery appends the packet to the destination's input-stream buffer and
  (for scheduled/forced) raises a STRM interrupt with that stream index; `op_pk_get(strm)` removes the head of
  that buffer. `op_strm_empty`, `op_strm_pksize`, `op_strm_flush`, `op_strm_connected`, `op_strm_max_index_*`
  inspect the ports. `op_strm_access(instrm)` raises an ACCESS interrupt in the module at the far end of that
  input stream (used by request-driven queue processes).
* A **statistic wire** connects output statistic index `k` of module A to input statistic index `j` of module B.
  `op_stat_local_write(k, v)` propagates `v` over every wire attached to `k`; a STAT interrupt is raised after the
  wire's delay when a trigger fires: `rising edge trigger` (v > previous, default enabled), `falling edge trigger`
  (v < previous, default enabled), `repeated value trigger` (v == previous, default disabled), `zero crossing
  trigger` (sign change, default disabled), `low threshold trigger` (crossing below `low threshold`), `high
  threshold trigger` (crossing above `high threshold`). The wire's value starts at 0. `op_stat_local_read(j)`
  returns the value most recently delivered on input `j`.
* **Subqueues** belong to a queue module (`subqueue` compound attribute, `count` of them, each with `pk capacity`
  and `bit capacity`, default infinite). Positions: `OPC_QPOS_TAIL` (-1), `OPC_QPOS_HEAD` (-2), `OPC_QPOS_PRIO`
  (-3) or an explicit index from the head. Priority insertion places the packet behind all packets of greater or
  equal priority (higher priority nearer the head, FIFO among equals); an unset priority is minus infinity.
  Insertion results: `OK` (0), `FAIL` (1, capacity exceeded; the packet stays with the caller and the subqueue's
  overflow count grows), `PK_ERROR` (2, invalid packet), `SEL_ERROR` (3, invalid subqueue). Statistics
  (`op_subq_stat` / `op_q_stat`): `PKSIZE` (0, packets now), `IN_PKSIZE` (1, packets ever inserted),
  `FREE_PKSIZE` (2), `BITSIZE` (3), `IN_BITSIZE` (4), `FREE_BITSIZE` (5), `DELAY` (6, queueing delay of the most
  recently removed packet **(assumption)**), `OVERFLOWS` (7). Selection flags `OPC_QSEL_*` pick the subqueue with
  the max/min of a statistic (ties: lowest index). `op_q_*` aggregate over all subqueues.

## 6. Statistics

`op_stat_reg(name, index, scope)` registers a vector statistic; `LOCAL` statistics belong to the module (owner is
the module's hierarchical name `node.module`), `GLOBAL` ones are shared by every module writing under that name
(owner is empty). `op_stat_write(h, v)` records `(now, v)`; `op_stat_write_t` records at an explicit time;
`op_stat_scalar_write(name, v)` records a scalar. Statistic names follow the reference convention
`Group.Statistic (units)`, e.g. `Traffic Sink.Traffic Received (packets)`. At the end of a run `Sim::write_results`
writes every vector and scalar through the results module (`RunWriter`); per-module buffers make this independent
of threads, and global statistics are merged by (time, module index).

## 7. Simulation control, attributes, topology

* `op_sim_time()` current time in seconds; `op_sim_end(l0..l3)` stops delivering interrupts and records the message;
  `op_sim_message`, `op_sim_error`, `op_prg_odb_print_*`, `op_prg_log_*` append to a per-module message log merged
  in (time, module) order.
* Object attributes come from an `AttributeStore` (interface, with an in-memory default) keyed by object id and
  name: `op_ima_obj_attr_get_dbl/int32/str/toggle/objid`, `_set_*`, `_exists`; simulation attributes
  (`op_ima_sim_attr_*`) come from the same store under the reserved object id of the network.
* Object ids: the network is object 0 (type `SUBNET_FIX`), nodes `NODE_FIX`, modules `PROC`/`QUEUE`, packet
  streams `STRM`, statistic wires `STATWIRE`, subqueues `SUBQ`. `op_id_self` is the module id; `op_topo_parent`,
  `op_topo_child(parent, type, index)`, `op_topo_child_count`, `op_topo_object(type, index)`,
  `op_topo_object_count`, `op_id_from_name`, `op_id_to_type`, `op_ima_obj_hname_get` navigate it; `op_topo_assoc`
  with direction IN (0) / OUT (1) lists a module's incoming / outgoing streams or statistic wires and a stream's
  source / destination module; `op_topo_connect(src, dst, type, index)` returns the index-th connection object
  between two modules.

## 8. Kernel integration and determinism

A processor/queue module is a `kernel` module whose handler decodes the `Message` into an interrupt and runs the
FSM (`Sim::dispatch`). All modules of one node share a partition (default: every node in partition 0; the user can
place nodes). Streams and statistic wires are same-partition kernel sends; forced interrupts are nested calls.
The current context (kernel `Context`, module, process, interrupt) is a thread-local stack so the free `op_*`
functions have the familiar reference signatures while remaining safe under the parallel kernel. Packet ids come
from a per-module generator (stream = module index), so ids are independent of partitioning and thread count.
Mutable state shared across partitions (attribute store, packet priority side table, process registry) is
mutex-protected and never iterated in a results-affecting order other than by key.

## 9. Known limitations

* Cross-node delivery (`op_pk_deliver*`, `op_intrpt_schedule_remote` to another node) works only when both nodes
  are in one partition or a kernel link with lookahead exists; the link module will provide those.
* `op_pro_svar_get`, `op_ima_obj_svar_get` need reflection and return `Unimplemented`.
* ICIs and packets are value handles (copy-on-write); `op_ici_destroy` releases the handle.
* Regular interrupts start at `intrpt interval` after time 0 **(assumption)**.
* Statistic `DELAY` meaning and the livelock budget are assumptions (section 5, 2).
* The coverage of each kernel procedure is listed in `process-kp-coverage.md` (generated by `netlab_process_kpcov`
  and checked by a test).
