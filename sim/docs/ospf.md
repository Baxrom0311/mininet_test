# ospf — OSPFv2 as process models on the NetLab engine

Library `netlab_ospf`, namespace `netlab::ospf`, tests `netlab_ospf_tests`.

> **The reference's source was read against this module on 2026-12-18**, the day the
> clean-room rule was lifted, and it produced seven recorded disagreements: O2-O7 and V1 in
> [`reference-findings.md`](reference-findings.md). That register is machine-checked and can
> only shrink. Anything there not marked VERIFIED is one reading's claim -- read both cited
> sides before acting on it.

The behaviour contract is `sim/docs/spec-ospf.md`, including its §20 (the corrections this
implementation found and verified). This file describes the **code**: what lives where, which
choices differ from the specification and why, and what is not implemented.

Nothing here is derived from OPNET source code or documentation text. The reference model was
studied for behaviour, names, numbers and orderings only; every line of this module is our own.

## 1. What is in the module

| file | contents |
|---|---|
| `include/netlab/ospf/constants.hpp` | every constant, enumeration and architectural value of spec §2, with `to_string` for each enumeration |
| `lsa.hpp` / `src/lsa.cpp` | the LSA header, the five v2 bodies, the instance wrapper, `lsa_compare` (spec §8.6), the modelled sizes of §7.5 and a deterministic byte encoding |
| `formats.hpp` / `formats.cpp` | the five packet formats of §7, their typed views, builders, parsers and the MTU-fit arithmetic |
| `config.hpp` / `config.cpp` | the attribute tree of §12: exact names, exact defaults, the symbol maps and the auto-cost formula |
| `stats.hpp` / `stats.cpp` | the statistic names of §14, the "value then 0.0" rate convention and the dimensioned per-process and per-area registration |
| `convergence.hpp` / `src/convergence.cpp` | the routing-convergence statistics of §14.5: the per-router object, the idle-timer rule that decides when a convergence cycle is over, and the two series it writes |
| `log.hpp` / `log.cpp` | the notification-log subcategories and limits of §15.1, every message text of §15.2-§15.4, and the per-module `Journal` that also answers the trace-tag predicate |
| `graph.hpp` / `graph.cpp` | the directed graph and the Dijkstra package of §9.3-§9.5: insertion order throughout, the bidirectionality hook, the equal-cost first-hop vector |
| `model.hpp` | the data model: `OspfRouter`, `OspfArea`, `OspfInterface`, `OspfNeighbor`, `VirtualLink`, `OspfRteTable` and `OspfModuleData`, plus every operation declared on them |
| `src/model.cpp` | accessors, the configuration seam, the DR/BDR election of §5.9, the adjacency helpers of §6.3/§6.6/§6.12 |
| `src/dispatch.cpp` | the two event-dispatch tables of §5.13 and §6.22 and the creation of the child processes |
| `src/send.cpp` | the three send paths of §5.7, §6.14 and §8.15, and the Hello builder of §7.2 |
| `src/lsadb.cpp` | lookup, installation, flushing, the MaxAge purge, the SPF schedule, the router-LSA and network-LSA builders and the deferred origination |
| `src/flood.cpp` | `area_flood` and `interface_flood` of §8.15, both kinds of acknowledgement of §8.16, the LS-Request filler of §6.7 |
| `src/statechange.cpp` | the two state-change functions of §5.10 and §6.10 and their side effects |
| `src/arrival.cpp` | the five arrival cases of §8.12 and the self-originated rule of §8.13 |
| `src/receive.cpp` | the common header check of §6.16 and the five receive handlers of §6.17-§6.21 |
| `src/interface_proc.cpp` | `ospf_interface_v2` and `ospf_virtual_interface_v2`, their timers |
| `src/neighbor_proc.cpp` | `ospf_neighbor_v2` and its three timers |
| `src/root_proc.cpp` | `ospf_v2`: module data, the registry record, IP discovery, the per-process router array, the packet hand-over |
| `src/process_proc.cpp` | `ospf_process`: the start sequence, the receive dispatch, the redistribution cache, failure/recovery |
| `src/spf.cpp` | the per-area graph build, the shortest-path tree, the routing-table entries, the inter-area, external and summarisation passes, the push into IP |
| `src/externals.cpp` | external routes, the default route, redistribution, `register_models` |

## 2. How it is wired into a node

A node runs three modules: `ospf`, `ip_encap` and `ip`, exactly as spec §17.3 describes.

```
 ospf  <-- stream 0 --> ip_encap  <-- stream 1/0 --> ip  <-- stream k+1 --> the links
```

* The root process registers in the process registry as `"ospf"` with `protocol = "ospf"`, which
  is how `ip_dispatch` finds it and how `ip_encap` maps protocol number 89 onto the stream pair.
* `ip_dispatch` wakes it with a remote interrupt, code 0 ("operate") or 1 ("the table will be
  imported"); those are the two arcs out of the root's `Init` state.
* `ip::RouteApi::attach(node)` gives the interface table and route installation. Routes are
  installed with `proto = Ospf`, `source_id = ` the OSPF process tag and the administrative
  distance of the path type.
* Packets go down with an `ip_encap_req_v4` ICI carrying `dest_addr`, `out_intf_index`,
  `connection_class = 1` and `TTL = 1`; they come back up with an `ip_encap_ind_v4` ICI, whose
  `interface_received` is what the common header check of §6.16 needs.
* The two link-local groups are joined through `RouteApi::multicast_join`, added to `ip` for this
  module (commit `fix(ip): link-local multicast membership for the routing protocols`). Without
  it `ip` refuses every multicast datagram and no link-state protocol can receive anything.
* `RouteApi::subscribe_events` registers the module for the observer codes -9001…-9004, which is
  what the root's FAILURE_OR_RECOVERY arc reacts to.

Configuration is handed to a module as a value before the run (`set_ospf_setup(module, setup)`),
the same seam `sim/modules/rtesupport` uses. `config.hpp` carries the exact attribute names and
defaults so that an attribute-tree reader can be added later without changing anything else.

## 3. Deliberate deviations from the specification

Each one is also listed in spec §20.7.

1. **The LSA sequence counter is per router.** The reference model has one counter for the whole
   simulation (§8.3); a single mutable integer touched by every partition cannot be deterministic
   (CONTRACT.md), and §17.4 asks for this change. Each `OspfRouter` starts at 0. The synthetic
   stub-network LSAs of §9.3 still consume numbers from it, so an SPF run still advances the
   counter exactly as the reference model's does — that is simplification 29 of §16 and it is
   reproduced, not fixed.
2. **Jitter is drawn from the owning process's own RNG stream**, through `ospf_uniform(rng, limit)`,
   instead of `op_dist_uniform`. A timer handler runs as a call interrupt, where our KP layer has
   no "current process" and `op_dist_uniform` would fail. The stream is the same one
   `op_dist_uniform` would have used, drawn at the same points and in the same order, so the
   determinism obligations of §17.4 hold.
3. **`op_pk_nfd_size_set` is not needed**, although §17.5 lists it as blocking. Each member of the
   model's `fields` structure is a named field of our packet format; the LSA and LSA-header lists
   travel as one variable-length byte field holding the encoding of `lsa.hpp`; and the modelled
   size is set with the layer's abstract-size override, which is the pattern `sim/modules/ip`
   already uses. Every size of §7 and every MTU-fit rule comes out exactly right, and a packet
   survives a copy and a partition boundary without any pointer travelling in it.
4. **Only `Network` entries are pushed into IP's forwarding table.** The ABR and ASBR host entries
   of §9.8 stay inside the OSPF routing table, which is where the specification puts them and
   where the inter-area and external passes read them.
5. **The neighbour model's bootstrap state is named `Bootstrap`.** The reference model calls both
   state 2 and state 9 `Init`; our FSM engine needs distinct names.
6. **Every state of all five models carries an explicit default self-arc**, as §17.2 requires,
   because our engine treats "no true condition and no default" as an error where the reference
   model silently stays put. Two executives are additionally guarded so that a stale invocation
   cannot have an observable effect: the `Down` exit executive of the interface model arms the
   first Hello only when the event really is `Intf_Up`, and the `Down` enter executive runs its
   teardown only for the three teardown events (which is what §5.5 and §6.13 say anyway).
7. **An NSSA area configuration is refused.** `area_type_from_symbol` returns nothing for the two
   NSSA symbols, instead of reproducing the half-configured area §10.3 describes.
8. **The notification log reads its four limits under their own names**, fixing the copy-paste bug
   of §12.1 (§16 item 30, which the specification itself says not to reproduce).
9. **The trace-tag predicate is the module's own.** `op_prg_odb_ltrace_active` is a constant false
   in our KP layer (§17.5), so `Journal::enable_trace(tag)` decides which of the §15.4 tags are
   active and the lines are recorded per module. A test enables the tags it wants and reads the
   lines back. **The wording of every line is ours**, not the reference model's: a diagnostic
   sentence is expression, not interface, and `sim/CONTRACT.md` forbids reproducing it. What is
   stable, and what a test asserts, is the tag of a trace line and the writer name of a log entry;
   the reference wording stays in the untracked `docs/opnet-study` notes. The statistic names,
   attribute names and log category/subcategory names *are* interface identifiers and are
   reproduced exactly.
10. **The routing table's two-version swap happens even when no IP module is attached**, so a unit
    fixture (and a node whose IP module is absent) still ends a calculation with a current table.
11. **A summary or AS-external installation dirties the routing table only when this router did
    not originate the LSA** (spec §20.11). The reference answers such an installation with a
    single-LSA incremental route add and schedules nothing; we have no incremental pass, so a
    *received* type-3/4/5 LSA dirties the table and a full calculation picks the route up, and a
    *self-originated* summary does not -- which is what makes an ABR quiesce instead of
    re-originating its whole summary set once per SPF hold interval for the rest of the run.
12. **The external pass applies the type-1 preference both ways and rewrites `path_type` on a
    win** (spec §20.8). The reference tests the preference in one direction only and never
    reassigns `path_type`, which makes the winner depend on which type-5 LSA arrived first.
13. **The intra-area pass keeps the cheaper of two areas' routes** (spec §20.10), where the
    reference lets the last area walked take the prefix-tree node, so the table depended on the
    order of the configured areas.
14. **`neighbor_rxmt_list_release` gives `rxmt_count` back wherever a retransmission list is
    emptied** (spec §20.9). No site in the reference does; a torn adjacency there pins every LSA
    it was still retransmitting in the database for the whole run.
15. **Every diagnostic text is ours**, not the reference model's (see §4a). Tags and writer names
    are the interface and are reproduced exactly.
16. **`ospf_setup_of` returns the setup by value.** It used to return a pointer into the
    process-wide setup map after releasing the mutex that guards it, and the caller dereferences
    it on a BeginSim interrupt, which in a partitioned run runs on several threads.
17. **`lsa_lookup` answers from a position index** beside each LSA list (`LsaIndex`), and
    `Graph::edge_exists` from an edge-key set, instead of scanning. Neither changes an order:
    the lists and the edge vector are untouched, the indexes are ordered `std::map`/`std::set`
    (never a hash, never iterated), and the LSA index validates every hit against the list, so
    it can only ever be slow, not wrong.

## 4. What is not implemented

* **OSPFv3.** The module is v2 only. `ospf_version` is carried and compared, and the header check
  drops a packet whose version does not match the interface's, but no v3 LSA type, no v3 header
  size and no v3 path exists.
* **MANET / MDR.** The interface type exists, the dispatch tables carry its cells and a MANET
  interface under a v2 process is rewritten to point-to-point with the log entry of §12.4 — but
  the MDR election, the LLS TLV block, differential Hellos and the MANET flooding rules are not
  implemented (spec §19.3 item 9 does not specify them either).
* **MPLS / CSPF / traffic engineering.** The router-LSA link entry carries the TE members of §8.7
  and they survive the encoding, but nothing sets them, the significant-change registration of
  §6.10 is a documented no-op and the `SIG_CHANGE` arc of §6.4 is never taken. The root's MPLS
  arc (code 60, process index 0 only) is implemented.
* **`transit_area_rtes_add` (RFC 2328 §16.3)**, which spec §9.7 runs twice between the inter-area
  pass and the "clear entries with no valid next hop" pass and §10.5 specifies. The cost: an
  inter-area destination whose ABR is reachable only through a transit area -- the virtual-link
  case -- keeps the infinite cost `node_entries_add` gave it and is then erased by the clear pass,
  instead of being repaired. `area.transit_capability` is computed and, for routing, unread.
* **Per-LSA skip-and-warn on a malformed packet.** Our decoder is strict: `decode_header_from`
  rejects an LSA type outside 1..5, so `parse_dbase_desc` / `parse_ls_update` fail and the whole
  packet is discarded (now with a `packet_decode_failed` warning in the journal, where it used to
  be silent). Spec §8.12 asks for the offending LSA to be skipped with a warning and the rest of
  the update processed, and §6.18's fatal error for an unknown type in a Database Description is
  specified; both are therefore unreachable in our port while the parser stays strict. The branches
  are kept, because they are the specified behaviour and a looser decoder would make them live.
* **Route maps** on redistribution and the per-prefix administrative weights of §12.3.
* **The LSDB text export** of §9.11 and the `Oms_Dim_Stat` rendering question of §19.1 item 5.
* **Authentication, graceful restart and demand circuits** are not implemented because the
  reference model does not implement them either (§11.1-§11.3). The 24 bytes the authentication
  fields would occupy are inside the 184-bit `header info` accounting, so packet sizes match.

## 4a. Keeping the clean-room rule honest

`sim/tools/opnet/cleanroom_scan.py` compares every word window of `sim/docs/spec-ospf.md`,
`sim/docs/ospf.md` and the module's sources against the reference tree (which lives outside the
repository and is named on the command line) on a normalised word stream, so re-wrapping a line or
turning a `%s` into a `{}` cannot hide a copy:

```
python3 sim/tools/opnet/cleanroom_scan.py ~/opnet_std/std/ospf \
    --allow sim/tools/opnet/cleanroom_allow_ospf.txt \
    sim/docs/spec-ospf.md sim/docs/ospf.md sim/modules/ospf
```

The allow file holds the 254 windows that collide because they are **identifiers** -- statistic
names, attribute names, enumeration and constant names, state and transition names, KP names --
which the contract requires us to reproduce exactly. A clean run therefore means "no new overlap",
and the run is clean today. Anything the tool reports that is a *sentence* is a violation to
paraphrase.

## 4b. The attribute interface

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

**The override rule.** This module already had its configuration as a C++ setup struct, and
existing scenarios and tests fill it programmatically. Declaring an attribute must not break
them, so the seam between the two obeys one rule: *an attribute whose current value differs from
the default its model declared wins over the setup struct; an attribute that is absent, or still
at its declared default, leaves the setup alone.* It is idempotent, it changes no run that does
not set an attribute, and a declared default is always the value **this port** falls back to --
never the reference's, where the two differ -- so a user who leaves a setting alone gets the
behaviour the module has always had. Where a reference default differs from the shipped one,
the attribute's own doc string says so.

Only `ospf_v2` declares attributes of its own in the reference, and it declares them here:
the simulation attributes of §12.1 (including the four log limits and `Routing Activity Idle
Timer`), the four compound roots of §12.2, the whole process row of §12.3, the interface row of
§12.4 and the area, summarization, virtual-link and external-route leaves of §12.5 and §12.6.
`ospf_process`, `ospf_interface_v2`, `ospf_neighbor_v2` and `ospf_virtual_interface_v2` declare
nothing, matching their own model files.

What the interface overrides is the module-wide and process-wide scalars; the per-interface,
per-area, per-virtual-link and per-external-route tables stay `OspfSetup`-driven, because their
row semantics would have to be invented rather than observed. Declaring the four log limits also
gave `Journal::set_limit` its first caller: before this change the limits were unreachable.

## 5. Tests

`netlab_ospf_tests`, 150 cases. Three harnesses:

* `tests/ospffix.hpp` — `in_process(fn)` runs one function inside a real process invocation (the
  packet builders, the statistic writers and every KP need one); `in_process_at(script, until)`
  runs a list of (time, function) pairs each in its own invocation, which is how the
  MinLSInterval window, the purge gates and the SPF schedule are observed at exact times.
* `tests/ospfnet.hpp` — multi-node topologies on the real `ip` module, so the OSPF packets really
  travel through IP. A broadcast segment hangs off a test-only hub module that copies a multicast
  datagram to every other port and a unicast one to the port that owns its address.
* `tests/ospfpeer.hpp` — a programmable module in `ip_encap`'s place, so a test can deliver a
  hand-crafted packet to a running process and read back exactly what it sends down. This is what
  the database-exchange and LSA-arrival rules need.

Beyond the acceptance tests, the wave-4 review added regression tests for each defect it found:
the summary-LSA flush, ABR quiescence and area-order independence (`test_areas.cpp`), external
route selection over both LSA orders (`test_areas.cpp`), the retransmission-count release and the
unconditional purge schedule and the LSA index (`test_lsadb.cpp`), the sorted neighbour list and
the static NBMA row (`test_bringup.cpp`), the Retransmission statistic (`test_stats.cpp`), the
self-loop state trace (`test_election.cpp`), the two inactivity-timer entry points
(`test_timers.cpp`), the virtual-link flood scope (`test_vlink.cpp`) and three further
determinism scenarios (`test_determinism.cpp`).

`tests/test_convergence_stat.cpp` covers the routing-convergence statistics of §14.5, which the
`ospf-convergence` validation case needed: the idle-timer rule driven directly (a cycle closing
one idle timer after the activity time it was given, a later timer never replaced by an earlier
one, an activity time already in the past, two separated disturbances, the timer value coming from
the attribute), the two series' sample values and their instants, and on the four-router chain of
`test_convergence.cpp`: one cycle per router for the bring-up, a second cycle that starts at a
link failure, and bit-identical numbers over a two-partition run at one and four threads.

Coverage of the 75 acceptance tests of spec §18: 1-10 (`test_packets.cpp`), 11-13 and 44-45
(`test_graph.cpp`, `test_lsadb.cpp`), 14-20 (`test_election.cpp`), 21-22, 30, 67
(`test_bringup.cpp`), 23-28, 54 (`test_exchange.cpp`), 31-39, 55 (`test_lsadb.cpp`), 40
(`test_lsa.cpp`), 41-43, 46-52, 57 (`test_spf.cpp`), 49, 53, 56, 58 (`test_areas.cpp`), 59-62
(`test_vlink.cpp`), 63-68 (`test_timers.cpp`), 69-71 (`test_stats.cpp`), 32-34, 46, 72-74
(`test_convergence.cpp`), 75 (`test_determinism.cpp`).

Three of them needed the specification corrected before they could pass: 14 (the first election
of a fresh segment has no BDR), 24 (the hold window is observable only when the slave's final
reply still carries headers) and 39 (the "nobody is exchanging" gate belongs to the purge a
neighbour schedules on reaching Full). All three are in spec §20.

## 6. Open items

1. **The `prg_djk` tie order is a documented choice, not a verified fact.** Spec §19.1 item 1 says
   the reference package's order could not be determined. Ours is edge insertion order, asserted
   by a test. Any multipath comparison against a real capture must settle this first.
2. **Absolute convergence times are only partly tested against the reference simulator.** Every
   number this module asserts was derived from the sources; the validate module's
   `ospf-convergence` case (`sim/validation/cases/ospf-convergence.md`) now compares, on a
   four-router single-area topology, the OSPF control traffic a router sends and receives, the
   re-convergence duration at two routers, and the converged database and routing table. What is
   still untested against the reference simulator: the bring-up timeline itself (the instant each
   adjacency reaches Full is not observable in the reference's batch output by any route we
   trust - it is not a statistic and the notification log has no batch converter), the DR/BDR
   election on a shared segment, multi-area behaviour and anything with an equal-cost tie. The
   remaining `[needs capture]` items of §18 are those.
3. **A type-5 LSA does not cross an area boundary** (spec §20.4). That is what the reference model
   does, and an inter-area external route therefore depends on the router-wide LSA list plus the
   single-LSA external pass at install time. A test for the multi-area external case is not
   written, because the behaviour it would pin down is itself a simplification worth re-reading.
4. **Redistribution is implemented but thinly tested**: the cache for redistributions that arrive
   before `Start Time` and the type-5 LSA one produces are covered by construction, not by a
   test that drives IP's redistribution sink end to end.
5. **`ospf_failure_recovery` re-originates nothing on recovery** beyond bringing the interfaces
   back up. §19.4 item 14 says the exact set of LSAs the reference model re-originates there was
   never verified.
6. **The per-process statistic registration is not gated on a dimension size.** §14.2 says the
   reference model registers them only while `process_index < op_stat_dim_size_get(...)`, and
   `op_stat_dim_size_get` is unimplemented in our KP layer; we register for every process.
7. **The OSPF routing table is still scanned linearly.** `OspfRteTable::find_next` /
   `find_next_mut` and `entry_add` walk `table.next`, and `push_into_ip` walks `table.current`
   once per entry of `table.next`, so building an N-entry table costs O(N^2). Measured on a
   three-router chain with one ASBR over 200 s in a release build: 3200 externals 0.043 s, 6400
   0.150 s, 12800 0.587 s — cleanly quadratic. The same `LsaIndex` trick does not transfer
   directly, because `find_next` matches `additional_route_dest_type` as well as
   `route_dest_type`, so one entry answers two keys; an index would have to carry both and be
   updated when `node_entries_add` assigns the second. The LSA-list scan, which was the other
   half of the same problem and the one that made *receiving* a database quadratic, is fixed.
   `lsa_neighbor_rxmt_list_purge` also still walks every interface's every neighbour's whole
   retransmission list on every `lsa_install`.
8. **The equal-cost tie-break on the ASBR's own cost (RFC 2328 §16.4 (6) (d)) is not
   implemented.** When two type-5 LSAs give a destination the same external cost, our port merges
   the two ASBRs' next hops; the reference first prefers the ASBR that is itself cheaper to reach
   and only merges on an exact tie there too (spec §20.8).
9. **The NETWORK-level convergence statistics are not implemented** (`convergence.cpp`). The
   reference's routing-convergence package keeps a second object, keyed by the top subnet and
   shared by every router in the network, and every router's trigger is forwarded to it; it writes
   `OSPF.Network Convergence Duration (sec)` and `OSPF.Network Convergence Activity` as *global*
   statistics. One object mutated from every partition is exactly what `sim/CONTRACT.md`'s
   determinism rule forbids us to copy directly - the same reason the LSA sequence counter is per
   router here (§3 item 1) - so only the per-router pair exists. For a single-area scenario the
   per-router pair carries the same information (`sim/validation/cases/ospf-convergence.md`), and
   the reference scenario's probe list collects the global number too, so the gap is measurable
   whenever it is wanted - the capture of 2026-12-10 converted only the four compared patterns out
   of the result container, so the staging text does not hold it and no number for it is claimed
   here. Closing it needs a partition-safe reduction, not a shared object.

## 7. Issues found against the reference simulator

Numbered, with the measurement behind each one. These are differences between this module and the
reference model, quantified rather than fixed.

**O-V1. The interface bandwidth is truncated to whole kbit/s on the reference side and not on
ours.** The reference's IP module reads the connected link's `data rate` in bit/s and stores the
interface's bandwidth user metric as `(int)(data_rate / 1000)` kbit/s; OSPF then multiplies by
1000 again before dividing the reference bandwidth by it (spec §5.11, §9.10). Our `ip` module hands
OSPF the rate in bit/s unchanged. So for a link rate that is **not** a whole number of kbit/s the
two sides can compute different costs: 1 000 600 bit/s gives the reference
`floor(1e8 / 1000000) = 100` and us `floor(1e8 / 1000600) = 99`. Every rate of the
`ospf-convergence` case is a whole number of kbit/s, so the case cannot see it; it is recorded
here because the smallest scenario that reproduces it is one link with an odd rate, and because
the fix is one truncation in one place once it is decided which side is right for our product.
No compared number disagrees today.

**O-V2. The bring-up convergence cycle's duration is quantised to a multiple of the SPF delay on
the reference side and continuous on ours.** MEASURED 2026-12-10 over the ten seeds of
`ospf-convergence` on both sides (`sim/validation/cases/ospf-convergence.md`), on the
`OSPF.Router Convergence Duration` series of r1 and r2 - so twenty (router, seed) pairs each side:

| | reference | ours |
|---|---|---|
| the cycle's closing instant | 24.35 .. 34.71 s, a different value in every run | **exactly 30.000000 s in all twenty** |
| the duration it writes | **25 s in nineteen of twenty**, 15 s in the twentieth (seed 9001, r2) | 20.13 .. 24.91 s, a different value in every run |

(The closing instants, per (router, seed) pair, are r1: 33.9656, 31.1625, 31.4486, 31.7348,
32.0209, 32.3070, 32.5932, 32.8793, 33.1655, 33.4516 and r2: 31.3358, 24.3498, 32.0289, 34.7080,
32.3872, 30.0663, 32.7454, 30.4245, 33.1036, 30.7827. An earlier version of this table said
"30.07 .. 34.71 s", which **excluded the one pair the finding turns on**: the minimum, 24.3498 s,
is seed 9001 at r2, i.e. exactly the pair whose duration is 15 s and not 25 s. It is also the
earliest-closing pair and the one with the earliest cycle start, 9.3498 s - a clue to the
scheduling rule this issue says is still to be measured. Note also that r1's closing instants are
themselves affine in the seed, for the reason recorded in `sim/docs/validation.md` §12: the
reference's start draw is.)

The quantity is the first OSPF process start-up after t = 0: every router draws its start from
`uniform (5, 10)` s, brings two or three adjacencies up, and installs the area's four router-LSAs
over a stretch of several seconds. The duration is `last activity time + Routing Activity Idle
Timer - first installation`, and the activity time is the routing table's *next scheduled SPF
time* (§3, `convergence.cpp`). So what differs is which instant the routing table reports as that
next SPF time during a cascade of installations:

* theirs lands on a grid: the duration is a whole multiple of the 5 s SPF delay in every run, and
  the only value other than 25 s is 15 s, which is 25 s less two slots. That is what a schedule
  anchored on the *first* installation of the cascade and spaced by the SPF Hold Time of 10 s
  produces - once a calculation is pending, a later installation does not move it.
* ours closes the cycle at a seed-**independent** instant, which means our last activity time is
  exactly 25.000 s whatever the seed, while the opening instant follows the random process start.
  So our duration is `30 - first installation` and varies continuously.

**What this is not.** It is not the SPF delay, the hold time or the idle timer, and it is not the
closing rule: the *re-convergence* cycle of the same runs - one link failure, a flooded LS Update,
one SPF - comes out at exactly 5.000 s on both sides in all ten seeds at both routers, to the last
bit the two arithmetics allow, and that is the number `ospf-convergence` compares. The disagreement
is confined to a cascade in which several installations are spread over seconds, which is what a
cold start is and what a single link failure is not.

**Why it is recorded and not fixed.** Deciding it needs the reference's SPF *scheduling* rule
rather than its convergence rule - which installation anchors the grid, and what the hold time does
to the next scheduled time - and that is a separate measurement against the `ospf` module's SPF
timer, not against this case. The smallest scenario it is known to reproduce in is this one with
the window moved to [0, 60) s; it has **not** been minimised further (a two-router, one-link
scenario would decide whether a cascade of more than one installation is needed at all, and that
measurement has not been made). Nothing in our model was changed to make the compared number
agree. The
bring-up is deliberately outside the case's window, which is why the case passes while this
stands, and leaving the window where it is was a decision taken before these numbers were read:
the case exists to compare one convergence cycle whose cause is known.

### `state_vars` describes our own state (2026-12-17)

This module's `FsmDef::state_vars` (and `temp_vars`) list the members its own classes declare, in
our names and our C++ types — not the reference's state-variable block, which is C in the
reference's header types and identifiers. `sim/CONTRACT.md`'s clean-room rule enumerates what may
be taken from the installation and a declaration is not on that list. The convention is in
`sim/docs/model-authoring.md`; the change and what it was measured against are in
`sim/docs/validation.md` section 28.
