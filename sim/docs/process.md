# process module (netlab::process) — behaviour spec

Library `netlab_process`. Depends on `core`, `kernel`, `packet`, `rng`, `results`.
This document records, in our own words, how the OPNET Modeler 14.5 process-model layer behaves
(learned by inspecting the standard model library with `strings`/`xxd`/python, and from the public
Kernel-Procedure API vocabulary) and how this module reproduces it. No OPNET text, code or file is
reproduced here; model, attribute, statistic and procedure names are public vocabulary.

Studied (read-only): `~/opnet_std/std/base/{acb_fifo,pc_fifo,pc_prio,pc_lifo,sink,dist_source}.pr.m`,
`base/sink.pr.c` (generated C), `traf_gen/{simple_source,bursty_source}.pr.m`,
`ethcoax/{eth_defer_v2,eth_mac_v2}.pr.m`, `ethernet/ethernet_mac_v2.pr.m`,
`wireless_lan/wlan_mac.pr.m`, `ethcoax/{ethcoax2_bridge_adv,ethcoax_station_adv}.nd.m`,
`include/oms_pr.h`, `utilities/oms/oms_pr.ex.c`, the module interrupt-setting attributes of all
353 shipped `.pr.m` files, the transition records of the queue models, a token inventory of every
`op_*`, `oms_*` and `OPC_*` name across `.pr.c/.ps.c/.ex.c/.h` and the printable strings of every
model file (405 `op_*`, 266 `OPC_*`), and the name list the simulation kernel itself carries
(704 `op_*`, 315 `OPC_*`), which is what `sim/docs/process-kp-coverage.md` records per procedure.
Items marked **UNVERIFIED** were not confirmed in those files.

Clean-room check used while editing this module: a 6-gram comparison of every source, test and
doc file of the module against every file under the reference install. The only overlaps that may
remain are intentional 1:1 vocabulary (procedure, constant, attribute and statistic names) and
short C declaration fragments; prose overlap is a defect. No OPNET text, code or file is in the
repository.

## 1. What a process model file contains (observed `.pr.m` layout)

A `.pr.m` is a tagged binary container (`MIL_3_Tfile_Hdr_` header). Values are `int32 tag` +
payload (`2` = 32-bit integer, `10` = length-prefixed string/blob, `0xFFFFFFFF` = separator); the
reader knows the schema, so the same tag carries different types. Each state/transition record is
terminated by its type name (`pr_state`, `pr_transition`). Observed content, in file order:

1. Model attributes: name, units, default (e.g. the queue model's `service_rate`, `bits/sec`,
   `9,600` — note the thousands separator; the display string and the number are both stored),
   description, optional symbol list (display string + number, e.g. the source's `Start Time`
   symbol `Infinity` paired with **-1.0**), and the module-level interrupt settings every process
   model carries. Each setting is stored as `<type> <B> <C> <value> 0xFFFFFFFF`, where `C == 2`
   means "inherited default, value as stored" and `C == 0x0A` "explicitly set"; decoding all 353
   shipped models gives these **verified defaults**:
   `begsim intrpt` **disabled** (default 0 in 158 models, explicitly 1 in 184 — the autonomous
   models: sources, queues like `acb_fifo`, sinks, MACs; the purely reactive ones such as
   `pc_fifo`, `eth_defer_v2` or `csma_ca` leave it off), `endsim intrpt` **disabled** (0 in 340),
   `failure intrpts` / `recovery intrpts` the string **"disabled"** (318 models at the default,
   the others "network wide" (21) or "local only" (7)), `intrpt interval` the double **-1e100**
   ("disabled", 352 of 353), `priority` **0**, `super priority` **0**. Then `subqueue`
   (`count`/`list`, with `pk capacity` / `bit capacity` defaulting to **+1e100** = unlimited) and
   `doc file`.
2. State variables (process lifetime) and temporary variables (per invocation).
3. Header block (macros used as transition conditions: the queue defines `ARRIVAL` = interrupt type
   is stream, `SVC_COMPLETION` = type is self, `QUEUE_EMPTY` = `op_q_empty ()`), function block.
4. One record per state: name, enter-executive lines, exit-executive lines, flags. The flag region
   differs between the single unforced state (`idle`) and the forced states (`init`, `arrival`,
   `svc_start`, `svc_compl`) of the FIFO queue; the exact bit is **UNVERIFIED**.
5. One record per transition: source/destination state ids, name (`tr_N`), **condition text**
   (`default`, a macro, an expression, or empty), executive text. The first record's header also
   carries the transition count, and the last state record names the initial state. Transitions
   are stored in file order, which is *not* the `tr_N` numbering: of the 426 condition blocks in
   the 172 generated `.pr.c` files, 138 emit their transitions in an order whose `tr_N` numbers
   do not increase, and the `default` transition is emitted **last** in all 184 blocks that have
   one, whatever order it was created in (e.g. `h323/h323_terminal_ras.pr.c` evaluates tr_2, then
   tr_28, then the default tr_14). Our engine reproduces that: the per-state list is evaluated in
   its stored order and the default is consulted only when nothing else is true.
6. Documentation: "General Process Description", "ICI Interfaces", "Packet Formats", "Statistic
   Wires", "Process Registry" (published/expected attributes), "Restrictions".

Statistics are declared with group, name, description, collection mode (`bucket/default total/sum`,
`.../sum_time`, `.../sample mean`) and draw style (`linear`). The sink registers
`Traffic Sink.Traffic Received (bits | bits/sec | packets | packets/sec)` and
`Traffic Sink.End-to-End Delay (seconds)`, each local and global.

## 2. FSM execution semantics (reproduced exactly)

From the generated code shape of `sink.pr.c` (`FSM_ENTER` → block switch → per state
`ENTER_(UN)FORCED` / `EXIT` / `INIT_COND`+`TEST_COND`+`TEST_LOGIC` / `TRANSIT_SWITCH`) and the
`.pr.m` tables:

* A process is **invoked** only because of an interrupt (or a direct parent invocation) and runs
  until the FSM blocks in an unforced state.
* **First invocation**: the initial state's enter executives run (`FSM_STATE_ENTER_FORCED_NOLABEL`
  for a forced initial state). If the initial state is forced, the chain continues.
* **Unforced state**: after its enter executives the process returns to the kernel. The next
  invocation resumes with that state's **exit executives**, evaluates the outgoing conditions, runs
  the chosen transition's executive, then the target's enter executives.
* **Forced state**: enter executives, then immediately exit executives, conditions, transition
  executive and the next state's enter executives — no blocking.
* **Conditions** are evaluated in declaration order; an empty condition is always true;
  `default` is taken only when no other condition holds.
* **Several true conditions**: the first in declaration order is taken. Evidence: the shipped sink
  model has two leftover states (`st_12`, `st_13`) and two *unconditional* transitions out of
  `DISCARD` (`DISCARD -> DISCARD` first, `DISCARD -> st_12` second); the model is used by every
  tutorial and works, so the kernel takes the first. `FsmEngine::ambiguous_transitions()` counts
  these cases for diagnostics.
* **Conditions** are evaluated in the stored order; the default is always evaluated last.
* **No true condition and no default** (unforced state woken by an interrupt it has no transition
  for, or a forced state without transitions): our choice is an FSM error — the process fails
  (further invocations are refused), the error is recorded in `Network::errors()`, nothing throws,
  and the module keeps running its other processes. **UNVERIFIED**: the generated code emits
  `FSM_TRANSIT_MISSING ("<state>")` for a state with no outgoing transitions (46 occurrences, the
  deliberate dead-end "END" states of the H.323 models), but nothing in the files shows whether
  the real kernel aborts the run or merely disables the process; that still has to be checked
  against the Kernel-Procedure/FSM documentation.
* An **unforced initial state** consumes the first invocation: the generated code enters the
  state and returns (`FSM_EXIT` saves the state's exit block), so the interrupt that caused it is
  not processed. A model that must act on its first interrupt either enables `begsim intrpt` or
  makes its initial state forced with an outgoing condition for that interrupt — which is exactly
  what `acb_fifo`'s `tr_1` (`init -> arrival` on ARRIVAL) is for. `pc_fifo`, whose initial state
  is unforced and which has no begsim interrupt, is permanently one arrival behind; its packets
  wait in the input stream, as they do in OPNET.
* Order of code inside one invocation:
  `exit(current) -> cond(trans...) -> exec(trans) -> enter(next) [-> exit(next) ... while forced]`.
* A forced-state loop is bounded (1,000,000 steps per invocation) and reported as `ForcedLoop`.
* The interrupt attributes (`op_intrpt_type/code/strm/stat/source/ici`) describe the **current
  event** for the whole invocation, including child processes invoked directly by the parent and
  modules entered through forced sends. A callback scheduled with `op_intrpt_schedule_call` also
  sees them (type `procedure`).
* **Nested delivery before begsim**: a module whose first invocation is a forced stream/remote/stat
  interrupt (because another module's begsim executive reached it) runs its initial state with that
  interrupt — OPNET's behaviour as well, and a known model-design pitfall. Models that need a
  nested exchange at time 0 schedule it with a self interrupt after the begsim phase.

## 3. Interrupts

Types used in the library (constants are public vocabulary): `OPC_INTRPT_BEGSIM`, `ENDSIM`,
`STRM`, `SELF`, `REMOTE`, `PROCESS`, `STAT`, `ACCESS`, `FAIL`, `RECOVER`, `REGULAR`, `PROCEDURE`
(`op_intrpt_schedule_call`), `MCAST` (**UNVERIFIED**: declared, never produced by this module),
`NETWORK_WIDE` (not reproduced).

| interrupt | produced by | observed usage |
|---|---|---|
| begsim | module attribute `begsim intrpt` at t=0, before any other event | `init`: attribute reads, `op_stat_reg` |
| endsim | module attribute `endsim intrpt` at the end time, after every other event of that time; after `op_sim_end` at the time the simulation ended | final statistic flush |
| stream | packet arrival on an input stream (`op_pk_send*`, `op_pk_deliver*`) | `op_pk_get(op_intrpt_strm())` |
| self | `op_intrpt_schedule_self(time, code)`; delivered to the **process** that scheduled it (a TCP connection child uses it for TIME-WAIT) | service completion, timers |
| remote | `op_intrpt_schedule_remote(time, code, objid)` / `op_intrpt_force_remote` to a module's root | commands between modules, carries the installed ICI |
| process | `op_intrpt_schedule_process(prohandle, time, code)` | wake a child; `op_pro_invoker` reports `OPC_PROINV_INDIRECT` |
| stat | statistic wire trigger | `op_intrpt_stat()` index, `op_stat_local_read(index)` |
| access | `op_strm_access(instrm)` by the downstream module, delivered at once to the stream's source with `op_intrpt_strm()` = the source's output index | passive queues (`pc_fifo`: forward one packet with `op_pk_send_quiet`) |
| fail / recover | failure/recovery of a node or module, if the module's `failure intrpts` / `recovery intrpts` is `local only` (own node/module only) or `network wide` (every failing object); `op_intrpt_source()` is the failing object's node | routing protocols use `network wide` and compare the source with their own node |
| regular | module attribute `intrpt interval` | periodic wake-up |
| procedure | `op_intrpt_schedule_call(time, code, fn, arg)` | TCP/OSPF timers (no FSM involvement) |

`op_intrpt_disable(type, index, ...)` / `op_intrpt_enable` / `op_intrpt_enable_all` (the Ethernet
deference model disables its statistic-wire interrupts during the interframe gap): a disabled
(type, index) pair is dropped on delivery; index `-1` means every index of that type. A **packet**
whose stream interrupt is disabled is still deposited in the input stream — only the invocation is
suppressed — so the destination can read it later with `op_pk_get`. The third argument of
`op_intrpt_disable` is ignored (**UNVERIFIED** meaning). `op_intrpt_clear_self()` cancels the
pending self interrupts of the current process.

**Re-entrancy.** A process that is already on the invocation stack cannot be entered again (an
FSM has one current state): `op_pro_invoke` of itself or of an ancestor, and a forced send or
access interrupt that loops back into a running module, are refused with `KpError::Reentrant` and
reported in `Network::errors()`. A refused forced send leaves the packet with the caller.

**End of the run.** `op_sim_end(lines...)` records the simulation time of the earliest call
(ties broken by module objid, so the value does not depend on which partition's thread got there
first) in `Network::end_time()`. The reference simulator stops at the current simulation time and
delivers the end-of-simulation interrupts at that time; we reproduce that as a *simulation-time
fact*: an interrupt is delivered unless its event time is later than `Network::end_cutoff()` =
`end_time() + NetworkConfig::end_lookahead`. Interrupts *at* the cutoff are still delivered (the
end is a time, not a latch), and scheduling is never refused because of the end — a refusal would
depend on when the announcement became visible; the event is simply not delivered. The endsim
interrupt runs at `end_time()`, and `op_sim_time()` reports that time during it.

Both quantities are model constants, so **the delivered interrupt set is identical for every
partition count and every thread count** — the hard determinism rule. What makes the cutoff
enforceable is the kernel's run-ahead cap (`kernel::Config::max_run_ahead`, set from
`end_lookahead`): a conservative window otherwise lets a partition that nothing can reach execute
the whole run in the first window, so it would still be delivering interrupts far past an end time
another partition declares later. With the cap, no partition has executed an event later than
`Tmin + end_lookahead <= end_cutoff()` when the end time becomes known, so the cutoff is a fact and
not a race. `end_lookahead` therefore trades fidelity for window parallelism, exactly like the
reference simulator's parallel event-execution time window:

| `NetworkConfig::end_lookahead` | `op_sim_end` | parallel windows |
|---|---|---|
| `0` (default) | exact: nothing later than the call is delivered | partitions only execute simultaneous events together |
| `L > 0` | interrupts up to `L` after the call are still delivered | partitions may run `L` of simulation time apart (set `L` to the model's smallest cross-partition stream delay and windows are as large as the old global `Tmin + Lmin` rule gave) |
| `SimTime::max()` | records the end time and message, drops nothing | unbounded run-ahead |

In the reference model library `op_sim_end` is only ever a *fatal configuration error* exit (RIP
with zero or several UDP processes attached, an unknown H.323 device role, a missing packet info),
never a normal stop condition - a normal run ends at the configured duration. The exact default
therefore costs nothing where it matters, and a model that is known to end at a fixed horizon can
set `end_lookahead = SimTime::max()` to get the kernel's unbounded run-ahead back.

The earlier design derived the grace from `Simulation::min_cross_lookahead()`, i.e. from a property
of the *partitioning* (and zero for a single partition), and never capped the run-ahead; the
delivered set then differed between one and several partitions. Regression tests:
`op_sim_end delivers the same interrupts for every partition and thread count` and `a positive end
lookahead widens the cutoff by the same amount for every partitioning` run a four-module chain for
1/2/4 partitions x 1/2/4/8 threads, built so that the upstream partitions would overrun without the
cap.

Simultaneous interrupts: kernel key `(time, priority, source, seq)`. The module attribute
`priority` (higher runs first) maps to the kernel priority `-priority`; `super priority` subtracts
another 1,000,000. Begsim is posted with the minimum priority, endsim with the maximum, both from the
kernel's external source, so at the end time every model event runs before endsim.

## 4. Streams, forced delivery, statistic wires

* **Packet streams** (`nd_packet_stream` records in `.nd.m`: `src stream [i]`, `dest stream [j]`)
  connect `src module / src index -> dest module / dest index` with a `delay` and an interrupt
  method. **The `delay` is ours and not theirs** - see issue P-V1 in section 14: a stream object of
  the reference carries no delay attribute at all, and a delay there is a property of the sending
  call. `op_pk_send` schedules a stream interrupt at `now + delay`; `op_pk_send_delayed` adds an
  extra delay; `op_pk_send_forced` (or a stream whose method is *forced*) invokes the destination
  **immediately, nested inside the current event**, ignoring the delay; `op_pk_send_quiet` places
  the packet in the destination's input stream without an interrupt — with a zero total delay the
  packet is there when the call returns (the pull idiom: `op_strm_access`, then `op_pk_get`).
  Each input stream is a FIFO: `op_pk_get` pops the oldest packet (which may be a quietly deposited
  one, not the one whose interrupt is being handled), `op_strm_empty/flush` inspect/clear it.
  `op_pk_deliver*` target any module's input stream without a connection.
  Across partitions the stream delay is the kernel lookahead (must be > 0); forced delivery, access
  interrupts and other nested invocations are refused with `CrossPartition`.
* **Statistic wires** (`nd_statistic_wire` records: source statistic name such as
  `Ethcoax.Deference Variable` or a transceiver channel statistic, destination `instat [i]`)
  connect a source module's local statistic to a destination input statistic index. The wire's
  settings are **attributes of the wire object**, read and written at run time with the ordinary
  attribute KPs — `op_ima_obj_attr_get/set (wire, "high threshold trigger", ...)` in the WLAN MAC,
  `"rising edge trigger"` / `"falling edge trigger"` in the Ethernet MAC — so this module
  publishes `rising edge trigger`, `falling edge trigger`, `repeated value trigger`,
  `zero crossing trigger`, `low threshold trigger`, `high threshold trigger`, `delay`,
  `interrupt method`, `src stat` and `dest stat` on every wire, and a write takes effect on the
  next `op_stat_write`. Decoding the five wire records of the shipped Ethernet station node model
  confirms that each wire carries exactly **two threshold doubles whose unset value is -1e100**
  (the collision wire differs from the other four only in holding `1.0` where they hold -1e100,
  and its documentation asks for that trigger to be switched on at the value 1.0), so a
  threshold is enabled by not being -1e100 rather than by a separate flag.
  On `op_stat_write` the wire compares the new value with the previous one (initially 0.0) and
  delivers a stat interrupt carrying the value when an enabled trigger fires: *rising edge*
  (new > old), *falling edge* (new < old), *repeated value* (new == old), *zero crossing*
  (old < 0 ≤ new or old > 0 ≥ new), *low threshold* (old > low ≥ new), *high threshold*
  (old < high ≤ new). The boundary belongs to the far side: the Ethernet MAC's collision input is
  a boolean statistic whose only transition is 0 → 1 against a high threshold of 1.0, so a strict
  comparison would never fire. Trigger defaults: rising and falling on, the others off
  (**UNVERIFIED** — the model documentation asks for exactly those two on the wires that use
  them, and the node-model records store the edge triggers explicitly, so the stored files do not
  settle the default). Delivery is scheduled after the wire delay or forced (nested).
  `op_stat_local_read(index)` returns the last delivered value, `OPC_DBL_INVALID` = **-1e100**
  before the first delivery (the deference model tests for exactly that value).
  **Sentinels:** OPNET's doubles for "disabled"/"no value" and "unlimited"/"infinite" are the
  exact numbers -1e100 and +1e100 (`OPC_DBL_INVALID`, `OPC_DBL_INFINITY` — 235 call sites,
  against one `OPC_INFINITY` inside a comment), not the IEEE infinities; routing models define
  their own infinity as the literal `1E100`.

## 5. Process hierarchy

* A processor/queue module hosts one **root process** created from its `process model` attribute.
  Root processes create **child processes** with `op_pro_create(model, parent_memory)` and run them
  with `op_pro_invoke(handle, argument_memory)` (synchronous, nested) or wake them later with
  `op_intrpt_schedule_process`. Children end with `op_pro_destroy(op_pro_self())`: a process that
  destroys itself (or an ancestor on the invocation stack) is reclaimed when the invocation unwinds;
  an idle process is destroyed at once. The root cannot be destroyed. Handles carry a generation, so
  a stale handle is invalid even after its slot is reused.
* `op_pro_self/id/parent/root/valid/equal/invoker/argmem_access/parmem_access/modmem_install/
  modmem_access/mod_objid/tag_set` behave as their names say; `op_pro_invoker(h, &mode)` returns the
  invoking process and `OPC_PROINV_DIRECT` (op_pro_invoke) or `OPC_PROINV_INDIRECT` (scheduled).
* **Process registry.** The registry is model-support library code, not a KP: `oms_pr.h` declares
  `oms_pr_process_register (node_objid, module_objid, prohandle, name)`,
  `oms_pr_process_discover (neighbor_objid, list, attr0_name, ...)`, `oms_pr_attr_set`,
  `oms_pr_attr_get (handle, name, type, ...)` and `oms_pr_print_registry (node_id)`, with the
  attribute kinds `OMSC_PR_OBJID/STRING/NUMBER/STRINGLIST/PROHANDLE/POINTER/INT32/INT64/INVALID`;
  `oms_pr_process_discover` alone has 442 call sites in the shipped models. Discovery is
  **scoped to one node** (that is the point of the neighbour objid: a per-node protocol stack
  binds to its own processes). Reproduced as `ProcessRegistry` (entries carry node and module) and
  the `netlab::process::oms` namespace with those five names; `kInvalidObjId` as the node searches
  the whole network. `STRINGLIST` is vocabulary only — our `AttrValue` cannot hold one, so
  `oms_pr_attr_get` refuses it. The four `op_pro_registry_*` names are **our** shorthand (no such
  KP exists) and are marked as such in the coverage table. Discovery results are ordered by
  handle, never by registration order (registration from several partitions is concurrent).
* **Per-process random stream**: `rng::Rng(seed, stream_id, substream)` with
  `stream_id = (node objid << 32) | module objid`, `substream = per-module process counter`
  (root 0, then 1, 2, ... never reused). It does not depend on the creation order across modules,
  on partitions or on threads.

## 6. Subqueues (queue modules)

Queue modules carry a `subqueue` list whose rows have `pk capacity` and `bit capacity`
(observed in the Ethernet station node model). `op_subq_pk_insert(subq, pk, pos)` with
`OPC_QPOS_HEAD`, `OPC_QPOS_TAIL`, `OPC_QPOS_PRIO` (before the first packet with a strictly lower
priority — FIFO among equals; the priority is the packet's `op_pk_priority_set` value) or an
explicit index. Returns `OPC_QINS_OK` / `OPC_QINS_FAIL` (over a capacity, or a bad index; a failed
insertion counts as an overflow and the packet is not taken). `op_subq_pk_remove/access(subq, pos)`
(removal from an empty subqueue counts as an underflow); `op_subq_empty`; `op_subq_flush`;
`op_subq_stat(subq, OPC_QSTAT_*)`: `PKSIZE`, `BITSIZE` and `DELAY` (mean time in queue of removed
packets) are confirmed names; `PKSIZE_MAX`, `BITSIZE_MAX`, `PKSIZE_AVG` (time average),
`BITSIZE_AVG`, `OVERFLOWS`, `UNDERFLOWS`, `DELAY_MAX`, `FREE_PKSIZE`, `FREE_BITSIZE`, `UTIL`
(time-average bit occupancy over the bit capacity; 0 for an infinite capacity) are
**UNVERIFIED** — the quantities are real, the spellings were not found in the kernel's name list
or in the model library. `op_q_*` aggregate over all subqueues (sums; maxima for `*_MAX`; for
`DELAY` the mean weighted by the number of delay samples, which excludes flushed packets because a
flush is a removal but not a delay sample). A capacity attribute of `+1e100` means unlimited
(`capacity_from_attr`), and the free-size statistics of an unlimited subqueue read `+1e100`.
`op_q_insert_time(pk)` / `op_q_wait_time(pk)` report when a subqueue last took the packet in; the
time travels in the packet, as the priority, stamp and creating module do.

## 7. Statistics

`op_stat_reg("Group.Name", index, OPC_STAT_LOCAL|OPC_STAT_GLOBAL)` creates a statistic owned by
the module (local) or shared by every registrant (global); registering the same name/index/scope
twice returns the same handle. `op_stat_write(h, v)` records `(now, v)`, `op_stat_write_t(h, v, t)`
records at an explicit time, `op_stat_scalar_write(name, v)` writes a scalar, `op_stat_annotate`
attaches text. Samples are buffered per module; `Network::write_results` writes local statistics as
vectors owned by the module's hierarchical name (`node.module`, dimensioned statistics as
`Name [index]`), globals as vectors owned by `(global)` merged by `(time, module objid, order)`,
and scalars in module order. Bucketing and the OPNET collection modes (`sum`, `sum_time`,
`sample mean`) are the reader's job (`results::BucketCollector`). The paired writes of the sink
(`v` then `0.0` for the `/sec` statistics) are reproduced as written.

**What a series opens with (the E-V8 family, 2026-12-12).** A model's statistic is attached to an
object - the module that registered it, or the topology object of an `op_stat_obj_reg` - and such a
statistic's vector opens with exactly one row at the run's start carrying **no value**, which the
reference's converter prints as `Undefined`; a `OPC_STAT_GLOBAL` statistic's vector opens with
nothing. That holds whatever the statistic measures (a counter, a rate, a level and a per-packet
value all behave the same here) and whether or not the model ever writes to it, so a statistic that
is registered and never written is a vector of exactly one row. MEASURED on the reference install
and verified over the 840 vectors of every series export this project has staged:
`sim/docs/validation.md` section 22 has the rule and the evidence,
`results::SeriesBounds` / `series_bounds_for(scope)` the mechanism. The row is **not a sample**: it
is not in `StatRec::samples`, `op_stat_read` does not see it, no statistic wire fires for it, and
`validate::reduce` drops it, so nothing a model or a comparison can observe changed when it landed.

## 8. Attributes and topology

`op_ima_obj_attr_get(objid, name, &value)` reads model attributes of any object through the
`AttrStore` interface (default map-backed; the model module can supply an `.nlm`-backed store).
A module is created with its process model's attribute defaults already published, together with
its interrupt settings (`begsim intrpt`, `endsim intrpt`, `failure intrpts`, `recovery intrpts`,
`intrpt interval`, `priority`, `super priority`), and streams and statistic wires with their own
attributes (above). Numbers in strings parse (`"9,600"` — OPNET stores the display string next to
the number), toggles accept `enabled/disabled`, `true/false`, `yes/no` or integers. **Symbolic**
values are *per attribute*: an `AttrDef` carries a symbol list pairing the display string with the
number a model reads, and the source's `Start Time` / `Stop Time` pair `"Infinity"` with **-1.0**,
which is the value the real model compares against. There is no global `"Infinity"` convention,
and the generic parser deliberately refuses symbolic text (it would otherwise turn `"Infinity"`
into an IEEE infinity). Compound attributes are `OPC_OBJTYPE_GENERIC` objects whose rows are generic
children (`op_topo_child_count(comp, OPC_OBJTYPE_GENERIC)` / `op_topo_child(comp, ..., i)` — the
`dist_source` model walks its "Distribution Specification" that way). `op_ima_sim_attr_get` reads
simulation attributes. Object types: the model library writes `OPC_OBJTYPE_NDFIX` (197 call sites) where the kernel's
own name list has `OPC_OBJTYPE_NODE_FIX`; both are offered, together with the mobile/satellite
node and subnet types, `LKSIMP/LKDUP/LKBUS/LKTAP`, `PTTX/PTRX/PTTXCH/PTRXCH`,
`RATX/RARX/RATXCH/RARXCH`, `BUTX/BURX/BUTXCH/BURXCH`, `ANT`, `COMP`, `PATH`,
`DEMAND_FLOW/DEMAND_CONN` and `WDOMAIN`, so a ported model can name them (nothing creates them
yet). `OPC_OBJTYPE_NETWORK` is **ours** (**UNVERIFIED**: it is in neither name list).
Topology: `op_id_self` (module), `op_topo_parent` (node), `op_topo_child(_count)`
by type, `op_topo_assoc(_count)` with `OPC_TOPO_ASSOC_IN/OUT/THROUGH` over streams and statwires,
`op_topo_connect(stream, module)` (far end), `op_id_from_name`, `op_id_to_type`, `op_topo_object(_count)`,
`op_ima_obj_hname_get` (`node.module`).

## 9. Distributions and utilities

OPNET distribution strings use OPNET's argument order (`simple_source` offers `exponential (mean)`,
`normal (mean, variance)`, `erlang (scale, shape)`, `gamma (scale, shape)`, `pareto (location, shape)`,
`triangular (min, max)`, `uniform (min, max)`, `uniform_int (min, max)`, `weibull (shape, scale)`,
`constant (mean)`, `lognormal (mean, variance)`, `poisson`, `binomial`, `bernoulli`, `geometric`,
`fast_normal`, plus `chi_square`, `extreme`, `laplace`, `logistic`, `power function`, `rayleigh`,
`scripted (filename)` which are not reproduced). `op_dist_load(name, a, b)` /
`op_dist_load_from_string` map them onto `rng::Distribution`: variance becomes a standard deviation,
`gamma/erlang (scale, shape)` become `(shape, scale)`, `pareto (location, shape)` becomes
`(shape, scale=location)`, the two-argument triangular is symmetric. `op_dist_outcome` draws from the
current process's stream; `op_dist_uniform(limit)` and `op_dist_exponential(mean)` are shortcuts.
`op_prg_list_*` is a list of element pointers with head/tail/index positions, `op_prg_mem_*` wrap
zero-initialised allocation, `op_prg_str_decomp` splits on delimiters, `op_prg_log_*` /
`op_prg_odb_*` / `op_sim_message` go to the network log (unordered across partitions; not a result).

## 10. Textbook models rebuilt in C++ (`netlab::process::models`)

| model | states (F = forced) | transitions, in stored order (OPNET's labels) |
|---|---|---|
| `acb_fifo` (one server, service = size / `service_rate`; `begsim intrpt` on) | init F, arrival F, idle, svc_start F, svc_compl F | tr_1 init→arrival ARRIVAL; tr_2 init→idle default; tr_3 arrival→svc_start !server_busy && insert_ok; tr_4 arrival→idle default; tr_5 idle→arrival ARRIVAL; tr_6 idle→svc_compl SVC_COMPLETION; tr_7 svc_start→idle; tr_8 svc_compl→svc_start !QUEUE_EMPTY; tr_9 svc_compl→idle default |
| `pc_fifo` (passive, pull; no begsim interrupt) | BRANCH, INS_TAIL F, SEND_HEAD F | INS_TAIL→BRANCH; SEND_HEAD→BRANCH; BRANCH→SEND_HEAD SERVICE (access); BRANCH→INS_TAIL ARRIVAL |
| `sink` (`begsim intrpt` on) | INIT F, DISCARD | INIT→DISCARD default (tr_12); DISCARD→DISCARD |
| `simple_source` (`begsim intrpt` on) | init F, generate, stop | init→generate default; generate→stop STOP; generate→generate |

State ids rise by two in record order (`acb_fifo`: init 9, arrival 11, idle 13, svc_start 15,
svc_compl 17), the first transition record's header carries the transition count (9 for
`acb_fifo`, 4 for `pc_fifo`, 6 for `sink`, which matches the six `FSM_CASE_TRANSIT`/
`FSM_TRANSIT_FORCE` entries of the generated `sink.pr.c`), and the last state record names the
initial state.

The source's and the queue's **state structure** is ours; their attributes, defaults, units,
statistics and arithmetic are the models':

* `simple_source`: `Packet Interarrival Time` = `constant (1.0)` (seconds), `Packet Size` =
  `constant (1024)` (bits), `Packet Format` = `NONE`, `Start Time` = 10.0 (secs),
  `Stop Time` = `Infinity` (secs), both times with the symbol `Infinity` = -1.0. The packet size
  is rounded **up**. Four local statistics of the group `Generator`: `Traffic Sent (bits/sec)`,
  `Traffic Sent (packets/sec)` (both written as the value then 0.0), `Packet Size (bits)` and
  `Packet Interarrival Time (secs)` (the outcome that scheduled this packet). No global
  statistics — `Traffic Source.Traffic Sent (bits|packets)` local+global is a *different* model's
  set (`traf_gen/bursty_source`).
* `acb_fifo`: `service_rate` 9,600 bits/sec, one subqueue, forwards with `op_pk_send_forced`, no
  endsim interrupt (the real model has none either: `idle` has no transition for it).
* `sink`: `Traffic Sink.Traffic Received (bits | bits/sec | packets | packets/sec)` and
  `Traffic Sink.End-to-End Delay (seconds)`, each local and global.

## 11. Module API summary

* `FsmDef` (states, transitions, attributes, SV/TV names, interrupt settings, subqueue count) is
  plain data; `Process` subclasses return it from `fsm()` and bind executives/conditions **by name**
  in `bind(Binder&)`. `fsm_to_json` / `Network::model_json` export the table for a diagram UI.
* `Network` owns the kernel `Simulation`, objects (dense `ObjId`s in creation order), attributes,
  packet formats, modules: `add_node(name, partition)`, `add_module`, `add_stream`, `add_statwire`,
  `add_compound/add_row`, `set_attr` (writes through to a stream's or wire's live settings),
  `attr_symbol`, `fail/recover/post_remote` (between runs), `run_until(end, final)`,
  `end_time/end_cutoff/after_end/end_module/end_message`, statistics accessors, `write_results`.
  `errors()` and `logs()` are sorted by `(time, module, order)`, so diagnostics are reproducible.
* Per-packet simulator state (priority, stamp, creating module, queue insertion time) lives in the
  packet itself (`packet::Attrs`, `Packet::attrs()/attrs_mut()`): it is freed with the packet,
  copies share it until a mutation detaches the body, `clone()` carries it over, and no lock is
  taken on the packet path.
* `kp` namespace: the `op_*` procedures operate on the thread-local current process context (set
  by the module handler for the duration of an invocation, including nested ones); outside an
  invocation they return `KpError::NoContext`; every KP either works or returns an explicit error.
  Coverage: `process-kp-coverage.md` (generated by `netlab_process_kpcov`, checked by a test).
* The authoring path (`sim/docs/model-authoring.md`) adds three entry points the MODULE calls
  rather than the state machine, each a virtual on `Process` that does nothing by default, so no
  model compiled into this build is affected: `reset_temporaries()` before every invocation (the
  generated class puts the model's temporary variables in a base and assigns it a fresh value
  there), `terminate()` once per live process at the end of the run (`Network::run_until`, in
  module creation order then slot order, after the last endsim interrupt), and `diagnostic()` when
  something asks (`Network::diagnose(module)` / `diagnose_all()`; nothing in a run does). Neither
  of the last two is an invocation: the FSM does not advance, no interrupt is current, and a KP
  that needs one answers `NoContext` while logging, statistics and scalars work.
* `generate` (model to C++ text) and `compile_model` / `load_model` / `load_models` (text to a
  cached shared object to a registered model) are the authoring pipeline. **A compiler is a
  runtime requirement of that path only**: the library builds and its whole suite runs on a machine
  with no toolchain, and a document whose models carry no code never reaches any of it.
* Threading: a module's state is touched only by its own partition; shared structures (attribute
  store, process registry, packet attribute table, error/log lists) are mutex-guarded; the results
  are merged in deterministic orders, so the same seed gives bit-identical statistics for any
  partition count and thread count (tested with 1/2 partitions and 1/2/4 threads; the end-of-run
  tests of section 3 cover 1/2/4 partitions x 1/2/4/8 threads).

## 12. Tests

FSM semantics (forced chains, default, first-true rule, enter/exit/transition order, errors, forced
loops, compile diagnostics), JSON export validity, subqueue disciplines/capacities/statistics,
stream delays / quiet / forced / access / deliver, statistic-wire triggers and disabling, self
interrupts with codes and cancellation, remote interrupts with ICIs and installed state, procedure
interrupts, begsim/regular/endsim/fail/recover, module priorities, `op_sim_end`, FSM errors through
the module, partitions, child processes (create/invoke/destroy, argmem/parmem/modmem, invoker mode,
registry, slot reuse), per-process RNG derivation, KP behaviour (attributes, topology, packet
fields, ICIs, subqueues, results output), `simple_source -> acb_fifo -> sink` M/M/1 against
`L = rho/(1-rho)`, `W = 1/(mu-lambda)`, utilisation and throughput over 12 replications, bit-identical
results across partitions/threads, and the checked-in KP coverage table (including a check that
every procedure name the reference kernel does not export is marked as ours).

Added with the review fixes: the end of the run (`op_sim_end` time, interrupts of the end's own
time, an earlier event of another partition surviving another partition's end, identical results
for 1/2 partitions and 1/2/4 threads), refused re-entrant invocations, packet attributes across
copy/clone/encapsulation, a queue with `begsim intrpt` disabled serving its first arrival, the
three failure modes, the interrupt-setting attributes, statistic-wire triggers as attributes and
the boolean threshold crossing, node-scoped `oms_pr_*` discovery, the typed indexed-field KPs with
queue timestamps and stream indices, the source's statistics/defaults/rounding, per-attribute
symbols, a packet deposited although its stream interrupt is disabled, and the delay-sample
weighting of flushed subqueues.

Added when the wave-2 kernel hardening and this module were merged: `op_sim_end` delivering the
same interrupt set for 1/2/4 partitions x 1/2/4/8 threads (and the same with a positive
`end_lookahead`), a cross-partition remote interrupt cancelled through `op_ev_cancel` that never
fires (compared against the one-partition run), and a cross-partition cancellation that comes later
than the lookahead being refused deterministically while the event still fires.

## 13. Known limits

* 76 declared KPs return `KpError::Unimplemented` (`op_sar_*`, `op_anim_*`, `op_apptrack_*`,
  radio/route/table/traffic-demand families, colours, mutexes, dimensioned statistics, position
  and state attributes, memory objects); see `process-kp-coverage.md`.
* `op_dist_load` has no `chi_square`, `extreme`, `laplace`, `logistic`, `power function`,
  `rayleigh` or `scripted` (missing in the `rng` module).
* A cross-partition `Evhandle` is cancellable (`op_ev_cancel` hands the kernel an anti-message),
  but only while the cancellation can overtake the event: `now + D(sender partition, destination
  partition) <= event time`, `D` being the kernel's partition distance (see sim/docs/kernel.md).
  Later, `op_ev_cancel` fails and `op_ev_pending` reports `false` although the event has not fired
  yet - deterministically, for any thread count, and counted in `Network::late_cancels()`. A model
  that cancels remote timers at least one link lookahead ahead of their time behaves identically
  for any partitioning; one that does not keeps `late_cancels() > 0` as the warning sign.
  Forced and nested deliveries (`op_pk_send_forced`, `op_strm_access`, `op_intrpt_force_remote`,
  `op_pro_invoke` across modules) require one partition by design.
* Statistic samples are buffered in memory per module until `Network::write_results`; long runs
  will need streaming into `results::VectorWriter`.
* An interrupt envelope is one heap allocation (the kernel message payload is a type-erased
  `shared_ptr`), and priority insertion into a subqueue is a linear scan plus a middle insert:
  both are accepted, the second because OPNET's positional semantics (FIFO among equals, explicit
  indices) are what a heap would lose.
* Event ordering within one time is the kernel key `(time, priority, source, seq)`, i.e. FIFO per
  source rather than globally; accepted per `CONTRACT.md`.
* `StateDef::x`, `::y` and `::has_position` (added 2026-12-17, `sim/docs/model-authoring.md` 4a)
  are **where the process editor draws the state**, and nothing in this module reads them. They
  live on `StateDef` rather than beside it because the editor's commands, the state-table encoding
  and `FsmEngine::compile` all address a state the same way and a side-car keyed by name would be
  the only one of the three that a rename could get wrong. `FsmEngine` ignores them, and a machine
  that differs from another only in them compiles to the same program.

## 14. Open items from the validation captures

**P-V1. A packet stream of ours has a `delay` attribute; a packet stream of the reference has
none.** Found 2026-12-10 while building the reference scenario for the validation case `mm1-queue`
(`sim/validation/cases/mm1-queue.md`, `sim/docs/validation.md` section 18), and it is a difference
in the *model format*, not in a number.

MEASURED, by having the reference simulator write out the code that recreates an installed node
model and reading the stream objects in it: the complete attribute set of a packet stream there is

    name, src stream, dest stream, color, intrpt method, src module, dest module, path

There is no `delay`, in that generated code or anywhere in the node-domain attribute documentation
of the installation. A delay on a transfer is a property of the **sending call**
(`op_pk_send_delayed` takes one) and of nothing else, so no scenario can put a delay on a stream and
no process model can read one back. Our `process::StreamAttrs::delay`, the `"delay"` attribute
`Network::add_stream` writes onto the stream object, and the "with a `delay`" in section 4 above are
therefore an extension of ours.

Why it exists: the conservative parallel kernel needs a positive lookahead on any stream whose
endpoints are in different partitions (`Simulation::connect` returns `ZeroLookahead` otherwise), and
a module graph is cut along streams. So the attribute is doing a partitioning job, not a modelling
one.

Why it is not simply deleted: a cross-partition stream has to declare *some* lookahead, and the
delay attribute is where our builders put it. What this issue records is that the quantity must
never be used as a model parameter, because a scenario on the reference side cannot carry it - the
`mm1-queue` case had a 1 ms stream delay that was 0.23 % of its compared sojourn time and had no
counterpart at all on the other side, and it is now 1 ps, the smallest positive value `SimTime`
holds, which is all the kernel needs. Two directions a fix could take, neither done here:

* express the lookahead as what it is - a per-stream (or per-partition-edge) lookahead field that is
  not an attribute of the modelled stream, and keep `op_pk_send_delayed` as the only way a model
  delays a transfer; or
* keep the attribute and have `Network::add_stream` refuse a cross-partition stream whose delay was
  not declared as a lookahead, so that a model parameter can never be read as one.

Until one of them lands, the rule for a case author is the one this case now follows: a stream delay
is a partitioning device, it is set to the smallest positive value that works, and it is carried
explicitly in the case's closed form so that it cannot hide inside a band.
