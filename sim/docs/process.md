# process module (netlab::process) — behaviour spec

Library `netlab_process`. Depends on `core`, `kernel`, `packet`, `rng`, `results`.
This document records, in our own words, how the OPNET Modeler 14.5 process-model layer behaves
(learned by inspecting the standard model library with `strings`/`xxd`/python, and from the public
Kernel-Procedure API vocabulary) and how this module reproduces it. No OPNET text, code or file is
reproduced here; model, attribute, statistic and procedure names are public vocabulary.

Studied (read-only): `~/opnet_std/std/base/{acb_fifo,pc_fifo,pc_prio,pc_lifo,sink,dist_source}.pr.m`,
`base/sink.pr.c` (generated C), `traf_gen/simple_source.pr.m`, `ethcoax/eth_defer_v2.pr.m`,
`ethcoax/{ethcoax2_bridge_adv,ethcoax_station_adv}.nd.m`, `include/oms_pr.h`, plus a text
inventory of every `op_*` and `OPC_*` token across `.pr.m/.pr.c/.ex.c/.h` (330 distinct procedure
names, 70 distinct constants). Items marked **UNVERIFIED** were not confirmed in the files.

## 1. What a process model file contains (observed `.pr.m` layout)

A `.pr.m` is a tagged binary container (`MIL_3_Tfile_Hdr_` header). Values are `int32 tag` +
payload (`2` = 32-bit integer, `10` = length-prefixed string/blob, `0xFFFFFFFF` = separator); the
reader knows the schema, so the same tag carries different types. Each state/transition record is
terminated by its type name (`pr_state`, `pr_transition`). Observed content, in file order:

1. Model attributes: name, units, default (e.g. the queue model's `service_rate`, `bits/sec`,
   `9,600` — note the thousands separator), description, and the module-level interrupt settings
   every process model carries: `begsim intrpt`, `endsim intrpt`, `failure intrpts` (default
   `disabled`), `recovery intrpts` (`disabled`), `intrpt interval`, `priority`, `super priority`,
   `subqueue` (`count`/`list`), `doc file`.
2. State variables (process lifetime) and temporary variables (per invocation).
3. Header block (macros used as transition conditions: the queue defines `ARRIVAL` = interrupt type
   is stream, `SVC_COMPLETION` = type is self, `QUEUE_EMPTY` = `op_q_empty ()`), function block.
4. One record per state: name, enter-executive lines, exit-executive lines, flags. The flag region
   differs between the single unforced state (`idle`) and the forced states (`init`, `arrival`,
   `svc_start`, `svc_compl`) of the FIFO queue; the exact bit is **UNVERIFIED**.
5. One record per transition: source/destination state ids, name (`tr_N`), **condition text**
   (`default`, a macro, an expression, or empty), executive text — stored and evaluated in creation
   order.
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
* **No true condition and no default** (unforced state woken by an interrupt it has no transition
  for, or a forced state without transitions): an FSM error. The process fails (further invocations
  are refused), the error is recorded in `Network::errors()`, nothing throws, the module keeps
  running its other processes.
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
| endsim | module attribute `endsim intrpt` at the end time, after every other event of that time | final statistic flush |
| stream | packet arrival on an input stream (`op_pk_send*`, `op_pk_deliver*`) | `op_pk_get(op_intrpt_strm())` |
| self | `op_intrpt_schedule_self(time, code)`; delivered to the **process** that scheduled it (a TCP connection child uses it for TIME-WAIT) | service completion, timers |
| remote | `op_intrpt_schedule_remote(time, code, objid)` / `op_intrpt_force_remote` to a module's root | commands between modules, carries the installed ICI |
| process | `op_intrpt_schedule_process(prohandle, time, code)` | wake a child; `op_pro_invoker` reports `OPC_PROINV_INDIRECT` |
| stat | statistic wire trigger | `op_intrpt_stat()` index, `op_stat_local_read(index)` |
| access | `op_strm_access(instrm)` by the downstream module, delivered at once to the stream's source with `op_intrpt_strm()` = the source's output index | passive queues (`pc_fifo`: forward one packet with `op_pk_send_quiet`) |
| fail / recover | failure/recovery of a node or module; `op_intrpt_source()` is the node | processes compare the source with their own node |
| regular | module attribute `intrpt interval` | periodic wake-up |
| procedure | `op_intrpt_schedule_call(time, code, fn, arg)` | TCP/OSPF timers (no FSM involvement) |

`op_intrpt_disable(type, index, ...)` / `op_intrpt_enable` / `op_intrpt_enable_all` (the Ethernet
deference model disables its statistic-wire interrupts during the interframe gap): a disabled
(type, index) pair is dropped on delivery; index `-1` means every index of that type. The third
argument of `op_intrpt_disable` is ignored (**UNVERIFIED** meaning).

Simultaneous interrupts: kernel key `(time, priority, source, seq)`. The module attribute
`priority` (higher runs first) maps to the kernel priority `-priority`; `super priority` subtracts
another 1,000,000. Begsim is posted with the minimum priority, endsim with the maximum, both from the
kernel's external source, so at the end time every model event runs before endsim.

## 4. Streams, forced delivery, statistic wires

* **Packet streams** (`nd_packet_stream` records in `.nd.m`: `src stream [i]`, `dest stream [j]`)
  connect `src module / src index -> dest module / dest index` with a `delay` and an interrupt
  method. `op_pk_send` schedules a stream interrupt at `now + delay`; `op_pk_send_delayed` adds an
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
  `Ethcoax.Deference Variable` or a transceiver channel statistic, destination `instat [i]`,
  numeric trigger/threshold fields whose exact layout is **UNVERIFIED**) connect a source module's
  local statistic to a destination input statistic index. On `op_stat_write` the wire compares the
  new value with the previous one (initially 0.0) and delivers a stat interrupt carrying the value
  when an enabled trigger fires: *rising edge* (new > old), *falling edge* (new < old),
  *repeated value* (new == old), *zero crossing* (old < 0 ≤ new or old > 0 ≥ new), *low threshold*
  (old ≥ low > new), *high threshold* (old ≤ high < new). Defaults: rising and falling on, the
  others off (the deference model's documentation asks for "rising and falling edge triggers" on
  the carrier-sense wire and the falling edge on the frame-waiting wire). Delivery is scheduled
  after the wire delay or forced (nested). `op_stat_local_read(index)` returns the last delivered
  value, `OPC_DBL_INVALID` before the first delivery (the deference model tests for exactly that
  value).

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
* **Process registry** (library support `oms_pr_*`: register under a name with attributes of kind
  objid/string/number/prohandle/pointer/int32/int64, discover by matching attributes): reproduced as
  `ProcessRegistry` and the `op_pro_registry_*` KPs. Discovery results are ordered by handle, never
  by registration order (registration from several partitions is concurrent).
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
`op_subq_stat(subq, OPC_QSTAT_*)`: `PKSIZE`, `BITSIZE`, `PKSIZE_MAX`, `BITSIZE_MAX`, `PKSIZE_AVG`
(time average), `BITSIZE_AVG`, `OVERFLOWS`, `UNDERFLOWS`, `DELAY` (mean time in queue of removed
packets), `DELAY_MAX`, `FREE_PKSIZE`, `FREE_BITSIZE`, `UTIL` (time-average bit occupancy over the bit
capacity; 0 for an infinite capacity). `op_q_*` aggregate over all subqueues (sums; maxima for
`*_MAX`; the removal-weighted mean for `DELAY`).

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

## 8. Attributes and topology

`op_ima_obj_attr_get(objid, name, &value)` reads model attributes of any object through the
`AttrStore` interface (default map-backed; the model module can supply an `.nlm`-backed store).
Numbers in strings parse (`"9,600"`, `"Infinity"`), toggles accept `enabled/disabled`, `true/false`,
`yes/no` or integers. Compound attributes are `OPC_OBJTYPE_GENERIC` objects whose rows are generic
children (`op_topo_child_count(comp, OPC_OBJTYPE_GENERIC)` / `op_topo_child(comp, ..., i)` — the
`dist_source` model walks its "Distribution Specification" that way). `op_ima_sim_attr_get` reads
simulation attributes. Topology: `op_id_self` (module), `op_topo_parent` (node), `op_topo_child(_count)`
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

| model | states (F = forced) | transitions, in declaration order |
|---|---|---|
| `acb_fifo` (one server, service = size / `service_rate`) | init F, arrival F, idle, svc_start F, svc_compl F | idle→arrival ARRIVAL; init→idle default; arrival→svc_start !server_busy && insert_ok; arrival→idle default; idle→svc_compl SVC_COMPLETION; svc_start→idle; svc_compl→svc_start !QUEUE_EMPTY; svc_compl→idle default |
| `pc_fifo` (passive, pull) | BRANCH, INS_TAIL F, SEND_HEAD F | INS_TAIL→BRANCH; SEND_HEAD→BRANCH; BRANCH→SEND_HEAD SERVICE (access); BRANCH→INS_TAIL ARRIVAL |
| `sink` | INIT F, DISCARD | INIT→DISCARD default; DISCARD→DISCARD |
| `simple_source` (attributes `Packet Interarrival Time`, `Packet Size`, `Packet Format`, `Start Time` = 10.0 s, `Stop Time` = Infinity) | init F, generate, stop | init→generate default; generate→stop STOP; generate→generate |

The source's state structure is ours (the real file was studied only for attributes and defaults);
the queue and sink follow the studied tables. The queue forwards with `op_pk_send_forced` and has no
endsim interrupt (the real model has none either: `idle` has no transition for it).

## 11. Module API summary

* `FsmDef` (states, transitions, attributes, SV/TV names, interrupt settings, subqueue count) is
  plain data; `Process` subclasses return it from `fsm()` and bind executives/conditions **by name**
  in `bind(Binder&)`. `fsm_to_json` / `Network::model_json` export the table for a diagram UI.
* `Network` owns the kernel `Simulation`, objects (dense `ObjId`s in creation order), attributes,
  packet formats, modules: `add_node(name, partition)`, `add_module`, `add_stream`, `add_statwire`,
  `add_compound/add_row`, `set_attr`, `fail/recover/post_remote` (between runs), `run_until(end,
  final)`, statistics accessors, `write_results`.
* `kp` namespace: the `op_*` procedures operate on the thread-local current process context (set
  by the module handler for the duration of an invocation, including nested ones); outside an
  invocation they return `KpError::NoContext`; every KP either works or returns an explicit error.
  Coverage: `process-kp-coverage.md` (generated by `netlab_process_kpcov`, checked by a test).
* Threading: a module's state is touched only by its own partition; shared structures (attribute
  store, process registry, packet attribute table, error/log lists) are mutex-guarded; the results
  are merged in deterministic orders, so the same seed gives bit-identical statistics for any
  partition count and thread count (tested with 1/2 partitions and 1/2/4 threads).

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
results across partitions/threads, and the checked-in KP coverage table.
