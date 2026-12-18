# `eigrp` — EIGRP, and the metric algebra it shares with IGRP

> **Known disagreements with the reference live in [`reference-findings.md`](reference-findings.md).**
> That register is the list this document defers to: an entry there is open until a pull request
> closes it, and a machine-checked test keeps the declared count honest. Anything this document
> says that the register contradicts, the register wins.

Library `netlab_eigrp`, namespace `netlab::eigrp`, module `sim/modules/eigrp`, tests
`netlab_eigrp_tests`. Depends on the public headers of `core`, `kernel`, `packet`, `netaddr`,
`process`, `rng`, `results`, `netmodel` and `ip`, and on nothing else.

The behaviour specification is [`spec-eigrp.md`](spec-eigrp.md), written from a clean-room study of
the real OPNET 14.5 standard model library. Every section number below is a section of that spec,
and §23 of it maps each section onto the file that implements it. Nothing here is copied from
OPNET sources, headers, model files or documentation; the names (states, attributes, statistics,
packet fields, constants) are the interface we have to reproduce.

## What is a process and what is not

Two process models, registered by `register_models(Network&)`:

| Process model | Class | Role |
|---|---|---|
| `eigrp` | `Eigrp` | the root, one per `eigrp` processor module: the attribute tree, the registry record, IP discovery, the node-level and global statistics, the simulation-efficiency stop timer, failure/recovery demultiplexing, and forwarding every received packet to the right child (§3) |
| `eigrp_as` | `EigrpAs` | one dynamic child per address-family row, i.e. per AS: the interface table, the topology table, the route table and all of DUAL (§4) |

Interfaces and neighbours are **not** processes — they are plain structures hanging off the AS, as
in the reference (§1). There is no interface process, no neighbour process and no adjacency state
machine: a neighbour exists from the first accepted Hello.

The per-AS protocol logic lives in `AsEngine`, which reaches the node only through `AsHost` (the
FIB, sending a message, timers, statistics, logs, traces). `EigrpAs` implements `AsHost` on the
`op_*` KP layer and `ip::RouteApi`; `tests/eigrpfix.hpp` implements it as a recorder, which is what
makes DUAL, summarisation, the message assembly and the failure paths testable without a network.
The FSM tables are real: the transition conditions of §4.2 test the state the common receive path
of §4.1 produced, so the state machine decides what runs.

## The data model in one page

* The topology table is a vector of destinations sorted by `(network, prefix length, summary rank)`,
  which is the reference's order (§5.3.1): a summary always sits above every entry it summarises,
  and that invariant is what the component lists are built from in one forward scan.
* **The route table is folded into the topology table**: the successors *are* the first
  `successor_count` routes of a destination, and a destination's routes are kept in ascending cost
  with insertion-order stability for ties. The reference keeps two index-parallel lists whose
  entries alias the same route records and treats a mismatch as a fatal error; this is deviation
  19.15, and it means no index-parallel invariant has to be policed.
* Every working list a handler collects (`updated`, `dual`, `replied`, `delete_dests`) holds
  **stable destination ids**, not indices (deviation 19.33), because inserting a destination in the
  same loop shifts every later index. List order — and therefore the order destinations appear in a
  message — is unchanged. Resolving an id is a binary search over a `(id, index)` list the table
  maintains in every mutator, not a scan: a link failure withdrawing n routes resolves O(n) ids and
  the scan made that quadratic. `TopologyTable::lookups()` counts the resolutions so a test can pin
  the cost per destination (`tests/test_tables.cpp`). Membership in a working list is answered by
  an ordered set once the list passes 32 entries — a link failure pushes every affected destination
  onto it, and the scan `add_unique` used was quadratic in the table — while short lists stay a
  bare vector and allocate nothing. The set is never iterated, so no order a result depends on can
  come from it.
* The sort of §5.3.1 is only *re*-applied when something can be out of order. The ordering key is
  never changed in place — an explicit destination that becomes a summarised component keeps its
  rank — so the head insert of deviation 19.13 is the only thing that dirties the table, and the
  sort after every received Update (19.4) returns immediately rather than moving the whole table
  and allocating `stable_sort`'s buffer.
* A summary destination's `routes[0]` is a copy of its cheapest component's best route and its
  `components` are the destinations it covers; `out_ifaces` is a whitelist for a summary and a
  blacklist for a component (§11.2).
* `Timer` is an opaque id the host maps onto a kernel event, so the engine never touches the kernel.

## Determinism

* The AS array is in attribute-row order, interfaces in IP interface index order, neighbours in
  discovery order (tail-appended), destinations sorted, routes cost-ordered and stable on ties.
* The **only** randomness is the start-time jitter `op_dist_uniform(1e-5)` added to the sampled
  `Start Time`, drawn from the process's own stream. A test asserts that two runs differing only in
  the seed converge to identical tables.
* No unordered container holds anything that reaches a result; the summary interface list is an
  ordered integer list that keeps duplicates, because its contents decide advertisement (§11.3).
* `tests/test_determinism.cpp` runs the 21.41 scenario (a five-router chain with a link failure at
  60 s and a recovery at 90 s) for 1/2/4 partitions and 1/2/4/8 threads and compares a byte digest
  of every node's topology table, neighbour lists, forwarding table and counters — and of every
  statistic series every module wrote, each sample with its simulation time in picoseconds, the
  global series, the logs, the errors and the end state. Converged structure alone would not
  notice a divergence that only moved events in time. The same runs assert the kernel's
  `late_cancels()` and `remote_cancels()` are 0, which is what a model whose results do not depend
  on the partitioning keeps them at.

## Deliberate divergences from the reference

Every one is a `Deviations` flag (`deviations.hpp`), defaulting to what the spec tells this port to
ship and reproducing the reference when set, so a test can assert both. The full list and its
reasoning is §19 of the spec; the ones that change observable behaviour are:

| Flag | Spec | What the reference does |
|---|---|---|
| `opnet_k5_formula` | 19.1 | puts `K3·delay` inside the denominator of the K2 term |
| `opnet_all_zero_k_test` | 19.2 | omits K1 from the "every K is zero ⇒ metric 1" test |
| `opnet_tie_feasibility` | 19.3 | keeps a route whose reported distance equals the new FD at the two pruning sites |
| `sort_after_update` (on) | 19.4 | does not re-sort the destination lists although the update handler can insert |
| `withdraw_fib_on_active` (off) | 19.5 | keeps the infeasible successor installed, updated to the worse metric — reproduced, because it is the better behaviour |
| `query_excludes_sender_only` (on) | 19.7 | excludes only the sender from a query triggered by a query, not its interface |
| `opnet_keep_successor_count_on_dual_complete` | 19.8 | does not reset `successor_count` before the recount at DUAL completion |
| `opnet_stale_query_neighbor` | 19.9 | leaves `query_neighbor` pointing at a neighbour that went down |
| `sia_timer` | 19.10 | has no stuck-in-active timer at all; `Active Time` is inert |
| `split_horizon_all_paths` | 19.11 | applies split horizon on the update-triggered-by-update path only |
| `opnet_module_wide_auto_summary` | 19.12 | keeps the per-AS `Auto Summary` in module memory, so the last AS read wins |
| `opnet_head_insert_redistributed` | 19.13 | inserts a redistributed destination at the head, breaking the sorted invariant |
| `rfc_external_tlv` | 19.16 | sends an external route as the internal TLV type with the internal 224-bit length |
| `opnet_redist_reliability_255` | 19.17 | hard-codes reliability to 255 in the explicit redistribution metric |
| `opnet_recovery_metric_zero` | 19.18 | installs a recovered connected network with a metric of 0 |
| `reliable_transport` | 19.22 | has no RTP at all: one unicast datagram per neighbour, no sequence numbers, acks or retransmissions |
| `stub_routing` | 19.25 | reads the two stub attributes and does nothing with them |
| `opnet_summary_ext_data` | 19.28 | strips the external data from a manual summary and keeps it for an auto summary, the inverse of its own comment |
| `opnet_summary_replace_no_upward` | 19.36 | never re-selects a summary's own route when its best component becomes more expensive, so the aggregate advertises a distance it cannot deliver |
| `opnet_recovery_head_insert` | 19.38 | inserts a recovered connected route at the head of the cost-ordered list and takes its metric as `best_cost` whatever the other routes cost |

Not switchable, because the reference's behaviour is a defect with no useful semantics: the three
uninitialised `port_info` reads (19.6) are resolved, the four leaks (19.14) cannot happen in owning
containers, the route-table aliasing (19.15) and the stale indices (19.33) are replaced, and the
three dead print/trace hooks (19.30) are wired up.

## The optional modes

Two behaviours the reference does not model at all are implemented behind their switch, because the
protocol has them and a later RFC-faithful mode will want them:

* **`reliable_transport`** (RFC 7868 §5.3): one outstanding packet per neighbour with a sequence
  number, the acknowledgement carried in the Parameters TLV, a retransmission timer and a retry
  limit that resets the adjacency. The sequence number and the acknowledgement ride in the
  Parameters TLV the mode attaches to every Update, Query and Reply, and the packet grows by that
  TLV's 96 bits plus a Sequence TLV's 64; both are this mode's own choice, not the reference's
  (which has no reliable transport at all) and not RFC 7868's header layout.
* **`stub_routing`** (RFC 7868 §5.6): the Stub TLV's flags ride in the Hello, a stub neighbour is
  never sent a Query, and a stub advertises only the route classes its flags name
  (`receive-only` advertising nothing).

Both are off by default so that a comparison run against the reference matches.

**The multicast flow-control rule has no object in this model.** RFC 7868's rule — hold the next
multicast Update until every neighbour has acknowledged the last one, and retransmit to the
laggards by unicast with the Sequence TLV's conditional-receive list — presupposes that
Update/Query/Reply are multicast. In the reference they never are: the only multicast is the Hello,
which is unreliable and carries no sequence number, and every Update, Query and Reply is one unicast
datagram per neighbour (§6.5, deviation 19.22). The reliable-transport mode above keeps that
addressing and makes each unicast reliable, which is the same guarantee by a different route and
needs no flow control: there is at most one packet outstanding per neighbour, so a slow neighbour
can only delay its own queue. Its sequence and ack numbers ride in the 120-bit `header` field,
which already reserves 32 bits for each, so switching the mode on does not change a single packet
size or traffic figure; an ack with nothing to carry is a unicast Hello with a non-zero ack field,
and the Sequence TLV is never emitted because its payload is exactly the conditional-receive list
this model has no multicast to gate. A faithful multicast mode would have to change the addressing first —
multicast the Update, keep a per-neighbour unacknowledged set, carry the Sequence TLV with the
addresses that must switch to unicast, and gate the next multicast on that set emptying — and it
would no longer be comparable against the reference at all, which is why it is not built.

## What EIGRP needs from `ip`

Everything through `ip::RouteApi` (`sim/docs/ip.md`): the wake-up remote interrupt with code 0, the
interface table, `install`/`withdraw`/`withdraw_next_hop`, the redistribution process interrupt with
its `ip_ext_route` ICI, and the link/node observer events −9001…−9004. Internal and external EIGRP
are installed under `RouteProto::Eigrp` and `RouteProto::ExternalEigrp` with the AS number as the
`source_id`, so they are separate owners in the FIB and two ASes do not take each other's routes.

One change to `ip` was needed and is a separate commit: a datagram addressed to the link-local
control block 224.0.0.0/24 is now delivered up instead of being dropped as unroutable multicast, and
`ip_encap` reads the outgoing interface from `multicast_major_port` for such a destination as well
as from `out_intf_index`. Without it a Hello could neither leave nor arrive.

## Attributes

`apply_config(Network&, ObjId, const NodeConfig&)` writes the `EIGRP Parameters` tree of §16.1 and
`read_config(ObjId)` reads it back; the process model only ever reads attributes. Two layout
differences from the reference, for the same reason `sim/modules/ip` has its own (ip spec 20.32):
a per-AS sub-table (`Hello Interval`, `Hold Time`, `Split Horizon`, `Bandwidth Percent`) is a column
of the interface row rather than a nested compound — the column holds either one value for every AS
of the interface or a string of `<as>:<value>` rows, and each of the three is resolved by its own
row lookup with its own fallback and its own log entry, as the reference resolves them (§16.2);
`AS(es)` says which ASes send updates on the interface and is not part of that lookup — and the
metric inputs an
interface contributes are columns of the row instead of being read out of IP's user-metric record,
which a process cannot reach. Every attribute §16.1 lists is stored, including the inert ones, so a
configuration round-trips; a test asserts that.

**The default that matters most for a comparison run:** `EIGRP Sim Efficiency` is *enabled* and
`EIGRP Stop Time` is 365 s (raised to the latest start time plus 125 s if lower), so EIGRP goes
completely silent after it. The acceptance tests disable it, as the spec's preamble says.

## The attribute interface

### The published interface, and what an empty one means

`FsmDef::attributes` is the list a model *declares*: the names, types, defaults, units, doc
strings and symbol maps that `process::Network` seeds onto a module at creation, that
`Network::attr_symbol` resolves display strings through, that the process editor encodes and
that the CLI lists. A model with an empty list cannot be configured from the CLI or the
interface at all.

An empty list is not automatically a gap. A reference `.pr.m` file's string table begins with
the model's *own* attributes and then the inherited module set (`begsim intrpt`, `doc file`,
`nd_module`, ... `super priority`); a model whose table starts straight at `begsim intrpt`
declares nothing of its own, and for that model an empty list here is the parity-correct answer.
Every model of this module was checked that way against the installed reference.

`eigrp` declares the whole `EIGRP Parameters` tree of §16.1 and §16.3 -- the process and
address-family row, the interface row, the eight simulation attributes, and every deviation
switch of §19 that the root already reads off its own module -- flat, each leaf under the dotted
path the model reads it by, which is the convention `sim/modules/rip` set. `Name`, a row's
identity rather than a setting, is not declared. `read_config` is the reader and every declared
default is the value it already fell back to, so publishing the interface changed no run.

`eigrp_as` declares nothing, and `eigrp_as.pr.m` declares nothing either.

## Tests

`netlab_eigrp_tests`, 125 cases. The acceptance tests of §21 are named after their numbers.

| File | What it covers |
|---|---|
| `test_metric.cpp` | the composite metric, the delay table and its GDF parser, the accumulation rules, the offset lists (21.1–21.5, 21.34–21.38) |
| `test_dual.cpp` | the feasibility condition, local computation, the active/passive machine, variance, the traffic share (21.11–21.19) |
| `test_summary.cpp` | the class boundary and its suppression rules, the whitelist/blacklist pair, manual summaries, split horizon (21.20–21.26) |
| `test_message.cpp` | the format's declared sizes, the TLV encoding's round-trip, MTU splitting, the withdrawal and unreachable TLVs (21.6, 21.9, 21.10, 21.16) |
| `test_failure.cpp` | the hold timer, node failure and recovery, link recovery, stuck-in-active (21.8, 21.30–21.32) |
| `test_redist.cpp` | the metric resolution's three branches, the external fields, internal beating external (21.27–21.29) |
| `test_processes.cpp` | the FSM tables against the spec's, the attribute round-trip, discovery over IP, the statistics (21.6, 21.7, 21.33, 21.39) |
| `test_acceptance.cpp` | convergence on a chain and a six-router mesh with hand-computed metrics and hand-computed convergence times, the query/reply cycle on a real topology (21.5, 21.13, 21.40, 21.42) |
| `test_determinism.cpp` | 21.41 |
| `test_modes.cpp` | the IGRP metric (§7.7), the reliable transport, stub routing, the RFC external TLV, several ASes on one node |
| `test_deviations.cpp` | one case per switch of §19 the other files do not already exercise both ways |
| `test_tables.cpp` | the topology table's id index against a scan through every mutation, the sort invariant and its dirty flag, the working-list type on both its membership paths, and the lookup budget a table load must stay inside |

Auto summary is switched off in the convergence topologies, because 10.x LANs with 172.16.x links
put every node on a class boundary and the summaries would replace the component advertisements;
summarisation has its own tests.

## Open items

* **No reference capture.** Every number asserted here is derived from the verified constants and
  formulas of the spec, not measured against the real simulator (§22 item 14). Running 4–5 of these
  scenarios in the reference and comparing aggregates is still to do, and it is what `sim/HANDOFF.md`
  lists as the next step for the whole project.
* **`op_stat_rename` is unimplemented in `process`,** so the per-AS statistics keep their
  registration names (`EIGRP AS.Traffic Sent (bits/sec)` with the AS index) instead of being renamed
  to `Traffic Sent (bits/sec) [AS 100]` (§17.2). `as_stat_display_name` computes the display name and
  a test pins it, but nothing renames the handle. Likewise `op_stat_dim_size_get` is unimplemented,
  so a per-AS statistic is never silently absent for an AS index beyond the declared dimension; the
  "only if collected" behaviour of `EIGRP AS.Routing Table Size` is driven by a configuration flag
  instead.
* **The metric component file is not read from disk.** `MetricComponentTable::parse` is the GDF
  parser spec 20.5 asks for and `MetricComponentTable::shipped()` is the shipped file's seven rows
  as a built-in default, with a test for each; what is missing is the step that opens the file the
  `EIGRP Metric Component Specification File` attribute names (`op_prg_gdf_read` is unimplemented
  in `process`, and no such file exists in this repository). A caller that wants another table
  sets `NodeConfig::metric_table` directly. The reference ends the simulation when the file is
  missing or empty; here the built-in table is used instead, which is why no scenario can fail
  for that reason.
* ~~**`oms_routing_convergence_register` has no equivalent.**~~ **Corrected 2026-12-18 (finding
  R1): it has two.** The helper is `utilities/oms/oms_routing_convergence.ex.c`, 40 KB of readable
  source in the reference installation, and `sim/modules/ospf/include/netlab/ospf/convergence.hpp`
  already implements its tau-and-cycle semantics here, with a test. The four convergence statistic
  names are registered directly and the two trigger sites of §17.3 are reproduced, but the shared
  convergence machinery OSPF, RIP and BGP will also want belongs in `ip` or a small `oms` module and
  **Closed 2026-12-18.** The machinery moved to
  `sim/modules/ip/include/netlab/ip/convergence.hpp` -- where the reference keeps it, one package
  every routing protocol registers with -- and this module now uses it. The two trigger sites of
  §17.3 call `convergence_trigger`, which writes nothing; the package's idle timer writes one
  `Duration` sample and a 1-then-0 `Activity` pair per cycle, so the Duration series is no longer
  empty and the Activity series is no longer a bare 1.0 per event. **The network-level pair is
  still unwritten:** the reference keeps it in one object shared by every router in the network,
  which `sim/CONTRACT.md`'s determinism rule does not let us copy directly.

  One difference remains, and it is small: the reference's handle hangs off the route table
  (`(my_as_params_ptr->route_table)->convergence_handle`), so one per autonomous system, and ours
  is per module. It is visible only on a node running several EIGRP autonomous systems, where the
  reference would report a cycle per AS and we report one covering all of them.
* **Route filters and offset-list access lists are this module's own**, an ordered permit/deny
  prefix list with an implicit deny (`RouteFilter` in `config.hpp`). The routing core's
  `PolicyEngine` owns the full prefix-list and route-map machinery; wiring EIGRP's `Route Filters`,
  `Offset Lists` and redistribution route maps onto it is the right long-term answer and is not done.
* **`Administrative Weight (Prefix)` is matched by containment in configured order**: a row applies
  to every prefix inside it and a later row overrides an earlier one where they overlap, which is
  the rule the attribute's own documentation describes — and why it asks for the rows to be ordered
  by increasing specificity. What is still not modelled is the row's second column, a
  wildcard mask rather than a prefix length, so a non-contiguous mask cannot be expressed
  (`prefix_admin_weights` is a list of `(prefix, weight)`; the routing core records the same gap,
  spec-ip-routing-core 26.3).
* **The simulation-report export of §17.4 is not implemented**: our results files replace it. The
  same goes for the route-table *import* of the `IMPORT` state: the state and its transition exist
  and the root stalls there, but nothing parses an imported table, so `LogKind::RouteImportLineError`
  and `RouteImportDiffNetwork` are defined and never written.
* **ODB traces never fire in a network run,** because `op_prg_odb_ltrace_active` is hard-coded to
  false in the `process` module. Every trace site of §18.3 is implemented and is exercised through
  the engine fixture, which answers the label query itself.
* **IGRP itself is out of scope.** What this module implements is the metric algebra the two share
  (§7.7, `igrp_metric_compute`); IGRP's own FSM, its three timers, holddown, poison reverse and
  periodic updates would need their own pass over the reference's `igrp` model.
* **The `netlab::process` KP layer maps `OPC_PROINV_DIRECT`/`OPC_PROINV_INDIRECT` onto the wrong
  enumerators** relative to OPNET's meaning (`InvokeMode::Direct` is "another process invoked me",
  which is OPNET's *indirect*). Nothing uses those two constants, so this module uses the
  enumerators with locally named aliases and the inversion is reported rather than changed.

### `state_vars` describes our own state (2026-12-17)

This module's `FsmDef::state_vars` (and `temp_vars`) list the members its own classes declare, in
our names and our C++ types — not the reference's state-variable block, which is C in the
reference's header types and identifiers. `sim/CONTRACT.md`'s clean-room rule enumerates what may
be taken from the installation and a declaration is not on that list. The convention is in
`sim/docs/model-authoring.md`; the change and what it was measured against are in
`sim/docs/validation.md` section 28.
