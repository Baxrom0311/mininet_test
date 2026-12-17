# isis — module notes

`sim/modules/isis`, library `netlab_isis`, namespace `netlab::isis`. The behaviour contract is
`sim/docs/spec-isis.md`, written from a clean-room study of the OPNET Modeler 14.5 standard model
library; this file records how the module is built, where it deliberately differs from the spec,
and what is still open.

> **The reference's source was read against this module on 2026-12-18**, the day the
> clean-room rule was lifted, and it produced one recorded disagreement, S1, in
> [`reference-findings.md`](reference-findings.md). That register is machine-checked and can
> only shrink. Anything there not marked VERIFIED is one reading's claim -- read both cited
> sides before acting on it.

## What is here

| file | what it holds |
|---|---|
| `include/netlab/isis/const.hpp` | the constants and enumerations of spec §2: interrupt codes, the `Level` bitmask, interface and neighbour states, the model's own contiguous PDU-type ordering, metric limits, the system and LSP option bits, the trace keys |
| `id.hpp` / `id.cpp` | the identifier type (bytes plus a canonical upper-case hex rendering), both comparison forms of §3.1, and NET parsing (§3.2) |
| `pdu.hpp` / `pdu.cpp` | the PDU and TLV structures field by field, the modelled byte arithmetic of §9 (including the PSNP header-constant defect and the TE sub-TLV surcharge), the header check, and our serialisation |
| `config.hpp` / `config.cpp` | the whole `IS-IS Parameters` attribute tree of §16 with its exact names and defaults, the attributes the simulation does not read included, and the simulation-wide attributes of §16.3 |
| `defs.hpp` | `System`, `Interface`, `IntfFsm` (one per interface and level), `Neighbor`, `LevelControl`, the LSP database and the IS-IS route table |
| `graph.hpp` / `graph.cpp` | the graph and shortest-path package the SPF runs on (§14.1, §21.7 item 1) |
| `log.hpp` / `log.cpp` | the seven log handles and the eight writers of §20, with the per-category limits |
| `stats.hpp` / `stats.cpp` | the four traffic statistics, their network-wide total, and a routing-convergence package (§18) |
| `formats.hpp` / `formats.cpp` | the `isis_pdu` packet format and the `isis_pkt_rcvd` ICI format (§9.1, §10.1) |
| `system.hpp` / `system.cpp` | the database operations, the route table, the push into IP, the interface and neighbour lifecycle |
| `interface.hpp` / `interface.cpp` | PDU transmission over IP, the hello PDUs, the acceptance checks, the DIS election, every periodic timer |
| `ls.hpp` / `ls.cpp` | flooding with SRM/SSN, the LSP receive path, the CSNP/PSNP merge, retransmission, LSP and pseudonode-LSP generation |
| `spf.hpp` / `spf.cpp` | the area graph, the SPF, the default route, the external routes, the route-calculation callback |
| `processes.hpp`, `root.cpp`, `intf_fsm.cpp`, `nbr_fsm.cpp` | the three process models: `isis`, `isis_interface_fsm`, `isis_neighbor_fsm` |
| `register.cpp` | `register_models()`: the three process models and the two formats into the registries, the way every other module registers its own |
| `tests/isisnet.hpp` | the test harness: router nodes with the node layout of §21.2, a LAN hub, a PDU injector and a static-route injector |

The three process models are written as process models on `netlab::process`: a state table of
states and transitions whose executives and conditions are bound by name, dynamic children
invoked synchronously with an argument block, and a neighbour process that destroys itself from
inside its own `Down` enter executive. Everything else is free functions over the per-node
`System`, which is installed as the module's memory, exactly as OPNET keeps its `.ex.c` files
around `IsisT_System`.

## Deliberate differences from the model

These are choices, not omissions. The spec corrections that were *verified against the reference
sources* live in `spec-isis.md` §24; what follows is where our port knowingly behaves differently
from the model.

1. **The LSP database is per node**, indexed by level with the area list as a filter, instead of
   the process-wide singleton keyed by (level, area set) that OPNET shares between every IS-IS
   system in the simulation (§11.1). Behaviourally identical, and it keeps a node's state inside
   the node, which a partitioned run needs.
2. **Sequence numbers start at 1**, so that 0 stays reserved for the "I know of this LSP but have
   not got it yet" placeholder of §12.4 (§11.3, T-18). OPNET starts at 0 and the two meanings
   collide.
3. **The PDU travels as bytes, not as a pointer.** OPNET stores the `IsisT_PDU` in the packet's
   `PDU Fields` structure field with a copy and a destroy procedure; we serialise it. The packet
   then has value semantics, `op_pk_copy` is a deep copy for free, a lost packet cannot leak a
   PDU, and no result can depend on an address. The modelled size is computed separately by the
   model's own arithmetic, so PDU sizes are unaffected (but see open item 2).
4. ~~A broadcast circuit's LAN id is initialised to its own `lan_id(system id, circuit id)`~~ —
   **not a difference.** `isis_intf_info_parse` sets each interface FSM's `lan_id_ptr` to exactly
   that, per level, before any FSM runs, so our initialisation agrees with the model. The earlier
   claim that the model leaves it nil until the first election was wrong; §24.3 now records the
   verified assignments. Kept here as a numbered entry so the list's numbering does not shift.
5. **The point-to-point IIH chain carries the interface FSM**, not the neighbour, because the
   model's argument is freed while the chain is still armed (§24.10). One consequence: after the
   last neighbour of a point-to-point circuit dies, our chain keeps sending IIHs until the
   interface goes down.
6. **`Stop` has a default self loop** that destroys an arriving PDU. In OPNET an event in `Stop`
   is a missing-transition abort, which would end the whole simulation run because one node is
   misconfigured.
7. **A parked interrupt keeps its receiving interface index** (§24.7), so the very first ISH of a
   run is delivered instead of dropped.
8. **The route-calculation damping uses two stamps.** §4.3's `last_rt_calc_time` ("when we last
   decided", written even when the call is deferred) and §14.2's `last_calc_time` ("when the SPF
   for this (level, topology) last ran") are separate fields here, because they are compared
   against different things.
9. **The graph and the convergence package live in this module.** §21.7 says both belong in
   `core` and `results`, shared with OSPF, RIP, BGP and EIGRP. They are here so that the wave-4
   protocol modules stay independent of one another; lifting them out is a mechanical change and
   should happen when the second protocol that needs them lands. The convergence package's
   quiet-period rule is ours (§18.2 could not be verified) and is a simulation attribute,
   `Isis_Convergence_Quiet_Period`, defaulting to 1 s.
10. **IPv6 is structural only.** The MT TLV, the IPv6 TLV types, the `IpSupport` masks and the
    two-topology bookkeeping are all present and exercised by the PDU sizes, but no IS-IS
    interface can be IPv6: the `ip` module has no IPv6 interfaces and its route API is IPv4-only,
    and §10.2 already notes that the model cannot really send on an IPv6-only interface either.
    An interface without a usable IPv4 address is skipped, so the case cannot arise.
11. **The TE and delay graphs and the `SIG_CHANGE` path are not ported** (§21.4): `GraphType`
    exists, `area_graph_get` builds only the metric graph, and the `SIG_CHANGE` transition
    condition is present and never true.
12. **Route maps and route policies are ignored** beyond the redistribution metric (§21.4), and
    `Not Configured` combined with `Use Default Metric` falls back to the attribute's own symbol,
    20, instead of asking IP for a vendor default we do not model.
13. **An interface with no attribute row is logged.** The model's writer for it
    (`isisnl_missing_interface_attr_row`) has no call site at all: the interface is skipped in
    silence (§24.15). We call the writer.
14. **The `Id` ordering operators are not the comparison functions.** `Id::compare` and
    `Id::compare_with_length` keep the model's `255` answer for a nil identifier, which is what
    its `== 0` callers need; `Id::operator<` and `operator==` have their own (length, bytes)
    total order, because a sorted container cannot use a predicate that answers "incomparable"
    (§24.23). The two agree for every pair of non-empty ids.
15. **Unvalidated inputs are bounded on the way in** (§24.21). Off the wire: an IIH's Holding
    Time is clamped to the standard's 16-bit field, and the LSP id of a received LSP or SNP
    entry must have the one shape §3.3 defines or the PDU is discarded. Out of the attribute
    tree: `Timers.Retransmit Interval` is clamped to what the tick counter can reach, and
    `sim_efficiency_check` clamps before truncating. The reference validates none of them --
    it decodes no field and range-checks no timer attribute -- and every one of them reached
    arithmetic that is undefined over its full range.
16. **The lookups the SPF path runs are indexed, not scans.** The area graph carries an ordered
    index per vertex kind, `Spf::compute` uses a binary heap, and the route table and the LSP
    database are binary-searched on the orders their inserts already maintain. Every one of them
    answers exactly what the model's scan answered -- the lowest-indexed match -- and the
    settle order, the equal-cost next-hop sets and the table and database order are unchanged;
    what goes is the quadratic growth (§21.7).
17. **`op_prg_pmo_*` and `op_pk_format_print_proc_set` were not needed.** §21.6 lists them as
    blocking KPs because every OPNET IS-IS object comes out of a named memory pool and the PDU
    print procedure is installed on the format. With owning smart pointers and a serialised PDU
    there is nothing to pool and nothing to print through the format, so `process-kp-coverage.md`
    needs no change for this module.

## Statistics

The `isis` process model declares **six local and three global** statistics, and registers none of
them (§18.1 — this paragraph said "declares none of its own" until 2026-12-17, which was the claim
that correction withdrew). This module registers the four promoted traffic statistics under the
names of the node model's promotion, plus `ISIS.Traffic Sent (bits/sec)` a second time in global
scope — the declared interface's third global name, which the reference describes as the
network-wide total — and writes them only when the module attribute `write isis traffic stats` is
on, so that a default run matches a reference capture sample for sample: zero samples. The four
convergence statistics are written by the package, from the two trigger sites of §18.2.

Two scopes of one name are two handles, as in `eigrp`'s `EIGRP.Traffic Sent (bits/sec)`. Every
router writes the same sample to its local handle and to the global one, so the global series is the
sum over the routers that write.

Unconditional, always-on diagnostics the tests read: the per-node `Counters` (PDUs sent and
received by type, LSPs generated and installed, retransmissions, SPF runs, elections, and the
notification codes posted at each of the three sites of §6.8) and, behind the module attribute
`isis record history`, a per-PDU trace with the time, type, interface, size and sequence number.
Neither is ever read for a decision.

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

`isis` declares the whole `IS-IS Parameters` tree, with the per-level leaves spelled out one
level at a time (`Timers.Hello Interval.Level-1`, `Timers.Hello Interval.Level-2`, and so on),
the six simulation attributes -- including `ISISC_RESULTS_LOG_LIMIT`, whose reference default of
25 is a copy of the previous row rather than the 128 its description gives -- and this port's own
two module attributes, `write isis traffic stats` and `isis record history`. `read_config` and
`read_sim_attrs` are the readers and every declared default is the value they already fell back
to, so publishing the interface changed no run.

`isis_interface_fsm` and `isis_neighbor_fsm` declare nothing, matching their own model files.

## Tests

`netlab_isis_tests`, 122 cases, 1511 assertions. Unit tests for the identifier comparisons and NET parsing, every
TLV length formula and the whole T-17 size table, the header check, the serialisation round trip,
and the graph package (simplex edges, equal-cost sets, zero-weight pseudonode merging, the
consider callback, insertion-order independence). Integration tests on real topologies, each with
hand-computed event times and costs: T-1 to T-3, T-5 to T-10, T-12, T-12b, T-13 to T-20, T-21 to
T-27, T-28 to T-33 and the determinism test T-34 over 1/2/4 partitions and 1/2/4/8 threads,
plus the administrative weight with its per-prefix override, a redistribution interrupt that
arrives before the start time, and a four-router diamond whose route table, failure time
(60.000 + 0.1 + 0.5) and recovery are all hand-computed.

The regression cases the wave-4 review added, each named after the defect it would have caught:

| case | what it pins |
|---|---|
| T-32b | a loopback with no `Interface Information` row is still built, listed and advertised (§16.2, §24.16) |
| T-36 | a router whose only circuit fails empties both the IS-IS table and its IS-IS FIB rows (§24.20) |
| T-37 | a level-1-2 router withdraws its level-2 routes when its level-2 link goes at both ends (§24.20) |
| T-38, T-38b, T-38c | the three repair sequences that deliver a redundant INTERFACE_UP, which `Point-to-Point`, `DIS`, `DIS-Other` and `Calc DIS` have no transition for (§24.19) |
| T-39, T-39b | a 32-bit Holding Time is clamped to the field width and the hold timer arms at the clamped value (§24.21) |
| T-40 | a `Timers.Retransmit Interval` beyond the tick counter's reach is clamped and counted without overflow (§24.21) |
| T-41 | areas `49` and `49.0001` are one area: the adjacency forms and one level-1 database is shared (§3.4) |
| T-42 | a malformed LSP id in an LSP or an SNP entry never reaches the database (§24.21) |
| T-43 | the model's asymmetric kill-neighbour paths, reproduced defect and all (§24.22) |

plus the unit cases for the `Id` total order with an empty id, the odd-length NET padding, the
area-prefix matching in both directions, the graph lookups' lowest-match equivalence, and the
packet-discard log limit's accounting.

Where a prediction in §22 turned out to be wrong, the test asserts the behaviour that the
reference sources show and §24 records the correction: T-6 (the DIS's hello rate and holding
time), T-15 (three CSNPs, not four) and T-33 (the last PDU at 80.000 on a point-to-point circuit and
85.000 on a LAN, not 90.000).

## Open items

1. **T-35, the comparison against the reference simulator, has not been run.** It needs a
   capture from the Windows VM on the server (`sim/docs/validation.md`, step 1 of
   `sim/HANDOFF.md`), and there is no `opnet.ref` for IS-IS yet. Every number in §22 that is not
   a direct consequence of a verified constant is still a prediction from reading the model.
2. **The size of an IS-IS PDU on the wire is not settled** (§24.8). The total is
   `8 * pdu_len + S`, where `S` is whatever the `PDU Fields` structure field contributes, and the
   three coherent readings of the `op_pk_nfd_set` size argument give `S = 0` (ours),
   `S = pdu_len` and `S = 8 * pdu_len`. The kernel documents the argument in bits, but two other
   standard models pass `sizeof (struct)` to it, so it looks like bookkeeping rather than wire
   size; we keep `pdu_len * 8`, the number the model's own bulk-size arithmetic was written to
   produce. One line of `pdu_to_packet` changes it when a capture settles the question.
3. **The convergence package's timing rule** is ours, not the model's (§23.5). When OSPF or
   another protocol lands, the rule and the package should move to one shared place.
4. **An IP route update is a withdraw plus an install here.** The three primitives are now read
   (§24.5): `_add` writes one IP row per next hop, `_delete` removes the destination's rows for
   the routing process, and `_update` rewrites the single row in place when both the old and the
   new entry hold exactly one next hop. Our FIB has no single-row rewrite, so every update is a
   withdraw followed by installs. The table content matches; a model that watched individual FIB
   change events would see one extra pair per updated single-hop route.
5. **The TE and delay graphs, `SIG_CHANGE`, route maps, route policies, the per-prefix
   administrative-weight table beyond a wildcard match, and IPv6** are all out of scope above.
6. **Multiple IS-IS processes per node** are not supported, as in the model (§19.18); the
   attribute tree allows them and row 0 is the only one read.
7. **A node failed by the kernel before the IS-IS start time is not detected.** §4.1 reads the
   node's `condition` attribute, which OPNET's kernel maintains; ours does not, so the check
   reads the attribute if a configuration set one (the test harness does) and otherwise assumes
   the node is up. A node that the kernel failed before the start time therefore starts IS-IS,
   whose first PDU then goes nowhere. The `ip` module would have to keep a node-failed flag for
   this to be exact (§21.4 assumes it does), and the contract keeps each module to its own
   sources. The one *observable* consequence this gap used to have is gone: the IP event relay
   could deliver a link recovery to a node that is down and then an INTERFACE_UP again when the
   node recovered, which disabled the interface process for the rest of the run;
   `link_fail_recover` now drops an INTERFACE_UP aimed at a circuit that is not in `Down`
   (§24.19, T-38).
8. **The level-2 external-reachability TLV's modelled length** is ours (§9.4, §23.3): OPNET
   computes it with the IP-internal setter over a structure that is not layout-compatible, so the
   number it produces is not predictable from the sources.
9. **A point-to-point circuit is stuck for good after an address-family mismatch** (§24.22,
   T-43). The reference's two kill-neighbour paths are not symmetric: the MT mismatch invokes
   the neighbour with KILL_NBR and the neighbour destroys only its own process, leaving the
   entry in the interface's list, where the peer's ISH finds a matching system id and has
   nothing to do. We reproduce it, defect and all, and T-43 pins it so it is not "tidied up" by
   accident. The path needs a mixed-family circuit or an injected peer to reach, and IPv6 is out
   of scope (difference 10), so nothing in a run of ours can get there today. If IPv6 interfaces
   ever land, this is the first thing to revisit — and the fix would be a deliberate divergence,
   to be recorded as one.

### `state_vars` describes our own state (2026-12-17)

This module's `FsmDef::state_vars` (and `temp_vars`) list the members its own classes declare, in
our names and our C++ types — not the reference's state-variable block, which is C in the
reference's header types and identifiers. `sim/CONTRACT.md`'s clean-room rule enumerates what may
be taken from the installation and a declaration is not on that list. The convention is in
`sim/docs/model-authoring.md`; the change and what it was measured against are in
`sim/docs/validation.md` section 28.
