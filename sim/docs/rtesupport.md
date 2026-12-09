# `rtesupport` — the IP routing core

Library `netlab_rtesupport`, namespace `netlab::rtesupport`, module `sim/modules/rtesupport`.

This is the control plane every routing protocol shares: the common route table (FIB) with its
sources, administrative distances, multipath, backups and defaults; static and connected routes;
interface up/down handling; route redistribution with its matrix, ICI and interrupt; route maps,
prefix lists and access lists; forwarding-table export and import; the registry-based discovery in
both directions; and the routing core's statistics, logs and attributes.

The behaviour specification is [`spec-ip-routing-core.md`](spec-ip-routing-core.md), written from a
clean-room study of the real OPNET 14.5 standard model library. Every section number quoted below
is a section of that spec. Nothing here is copied from OPNET sources, headers, model files or
documentation.

## What is a process and what is not

The routing core is **not** a process: it is support code that the node's IP root process owns and
that every routing protocol of the node reaches (spec 1). Three things around it *are* process
models, and they live here:

| Process model | Role |
|---|---|
| `ip_rte_support` (`RteSupport`) | the control-plane process: it creates the common route table and the static route table, publishes the registry record, inserts the connected and local routes, parses the static routes and the default networks, publishes `routing information`, wakes the routing protocols, redistributes the seeded table, drives the forwarding-table export and handles the link/node failure and recovery events (spec 4, 12, 16.2, 5.5) |
| `ip_rte_distrib_cpu` (`RteDistribCpu`) | the backplane CPU of slot-based processing: it reads `Backplane Transfer Rate` and `ip slot information` and creates one slot child per populated slot (spec 17.1, 17.2) |
| `ip_rte_slot` (`RteSlot`) | one line-card CPU; the inter-slot hand-off of spec 17.5 |

In the real model the control-plane work sits inside the IP root process `ip_dispatch`. It is a
separate process model here for two reasons: the routing core can then be driven and tested on its
own, and `sim/modules/ip` can adopt it without a circular dependency. `CoreSetup` is the seam: it
is the node configuration the process picks up, and `sim/modules/ip` already parses exactly that
out of the node's attribute tree. The central CPU of spec 17.1 is not duplicated here — it exists
as `ip_rte_central_cpu` in `sim/modules/ip`.

## Headers

| Header | Contents |
|---|---|
| `ids.hpp` | protocol codes, routeproc ids, normalisation, printed names, custom-protocol registration, the per-interface protocol enumeration, the node-wide bitmask, the interface pseudo-indices, the interrupt codes (spec 2, 5.2–5.4, 21) |
| `prefix.hpp` | the family-generic, *unmasked* prefix key and address (spec 6.1, 10.4) |
| `table.hpp` | `CommonRouteTable`: the whole of spec 6–12 and 19–20 |
| `redist.hpp` | the redistribution matrix, the four types, the two metric-sentinel sets and the vendor/OS matrix (spec 13.1, 13.2, 14.3–14.5) |
| `redist_config.hpp` | the `Redistribution` configuration tree and the algorithm every protocol runs once per source protocol (spec 14.1, 14.2) |
| `policy.hpp` | route maps, prefix lists, ACLs, AS-path and community lists, the evaluation of 15.5, the packet-side hooks of 15.7 and the per-protocol callbacks of 15.8 |
| `otable.hpp` | the nine-column forwarding-table export and the row/column parser (spec 16) |
| `connected.hpp` | the interface view the table asks its four questions through, the connected and local routes, interface up/down (spec 5, 12) |
| `attributes.hpp` | every attribute name, symbol map and default of spec 17.2 and 18, the administrative-distance defaults of 18.4, the CPU statistic names of 17.4 |
| `registry.hpp` | the ICI formats, the `routing information` record store, the publication and lookup of spec 3 and 8.3.1, and the default redistribution injector of 13.6 |
| `processes.hpp` | the three process models and their configuration |

## The table in one page

* One Patricia tree per address family (`netaddr::Ipv4PrefixTable` / `Ipv6PrefixTable`), created only
  for the families that are active on the node; the IPv4 **default route is not in the tree** and is
  reached only through the lookup's miss branch (spec 9.1, 10).
* An entry is owned by the routing process with the lowest administrative distance. The four
  insertion cases of spec 7 are ordered by `(admin distance, routeproc id)` and **never** by metric:
  a second route from the same owner at the same distance always becomes another next hop, so
  unequal-cost multipath is the table's default behaviour and it is the protocol's job not to offer
  paths it does not want load-balanced.
* The losers are kept in a per-entry backup list, ascending by administrative distance, with an
  equal distance sorting *in front of* the entries that already hold it. On withdrawal the head
  backup's owner is called back through its `routing information` record, which re-installs its own
  route (spec 8.3).
* A next hop is chosen with probability `(1/metric_i) / Σ(1/metric_j)` over the first
  `min(threshold, n)` hops, drawn from the **calling** process's RNG stream (spec 9.3, 9.4).
* There is no ageing, no expiry and no timer: the only event the core produces is the
  redistribution process interrupt, at the current simulation time (spec 8.5, 21).

## Determinism

* Every container whose iteration can reach a result is ordered: the routing-process vector and the
  redistribution matrix are sorted by routeproc id, the policy filter tables are `std::map`, and the
  tree's pre-order walk yields entries sorted by (family, network, length), so the exported table
  and the test digest are pure functions of the contents.
* The one random draw (`next_hop_pick`) takes its uniform from the caller, so a node's forwarding
  sequence does not depend on what other nodes did first (acceptance test 69).
* The `routing information` records are kept in a store keyed by (node, attribute name) and the
  registry attribute carries the node objid, so no pointer value can influence a result. The one
  place a pointer travels is the `ip_ext_route` ICI's `redist info` attribute, which is only ever
  dereferenced by the receiving protocol of the same node — never compared, ordered or printed.
* Acceptance test 68 runs a 20-node scenario with two protocols per node and redistribution
  configured both ways, and asserts a byte-identical digest for 1/2/4 partitions and 1/2/4/8
  threads.

## Deliberate divergences from the real model

Each one is a defect of the original that this implementation fixes. The fix is a flag on
`CommonRouteTable::deviations()`, so a test can assert both behaviours and the divergence stays
visible.

| Flag | Spec | What the real model does |
|---|---|---|
| `metric_zero_as_weight_one` | 22.1 | sums `1/metric` and divides by zero when a hop's metric is 0 |
| `replace_clears_all_hops` | 22.4 | iterates the *capped* hop count on replacement and leaves the surplus hops behind under the new owner |
| `fix_failed_promotion` | 22.21 | leaves a poisoned entry (distance infinity, stale hops, still returned by lookups) in the tree forever on any of the three failed-promotion exits: no `routing information` record, no fast address for a classful destination, or an install procedure that re-adds nothing |
| `whole_table_skips_absent_family` | 22.14 | leaves the whole-table redistribution function instead of skipping an absent address family, so an IPv6-only node redistributes nothing |
| `fix_empty_update_hop_list` | 22.22 | an in-place update naming a next hop the entry does not hold empties the entry's whole hop list and leaves the empty entry in the tree, where it wins longest-prefix match and blackholes the prefix |

Three further divergences are not switchable: the destination cache stores its creation time as a
double rather than a single-precision float (22.6), the table takes no lock at all because each
node's table lives inside its own partition (22.20), and a cyclic route-map `next map` chain is
reported as a configuration error rather than recursed into until the stack overflows (22.23) —
the original behaviour there is a crash, so no test could assert it.

## What `sim/modules/ip` gained

The two items the wave-3 reviewers left open (spec 24.2) are now in `sim/modules/ip`:

* redistribution is delivered to each registered routing process as its own **process interrupt**
  with code −100 carrying an `ip_ext_route` ICI, instead of a C++ callback running inside the
  installing protocol's own call; `RedistAction` carries the model's numbering (ADD 0, WITHDRAW 1,
  UPDATE 2, UPDATE_DIRECT 4, 3 unused) and a connected entry is announced as UPDATE_DIRECT;
* `routing information` is published on IP's own registry record once the static table has been
  parsed.

The full matrix and engine of spec 13 live here, in `CommonRouteTable`; `sim/modules/ip` owns the
delivery mechanism and the registry publication.

## Tests

`netlab_rtesupport_tests`, 165 cases. The acceptance tests of spec 25 are named after their
numbers; `test_acceptance.cpp` adds a five-node line topology whose converged table is written out
by hand entry by entry, with hand-computed install times (`|i − j| × link delay`) and a
hand-computed convergence time of `(N−1) × link delay`, a redistribution scenario in which a second
protocol takes every prefix over at distance 110 and leaves the first as the backup, a
failure/recovery scenario that promotes a static backup and then loses the prefix again, and an
interface failure that withdraws its connected and local routes.

`test_regressions.cpp` holds one case per defect the module's three wave-4 reviewers found, each
named after it and each written so that it fails on the code as it stood before the fix. Where the
fix is a `Deviations` flag the case has a flag-off section that reproduces the original behaviour.

## API changes made while fixing the reviewers' findings

Everything below is source-compatible for a caller that does not want the new behaviour, except
the one removal.

| Change | Why |
|---|---|
| `withdraw_connected_routes_of` gains a defaulted `bool manet` | the withdrawal has to build the same prefix the insert did (spec 12) |
| `Fib::register_routing_process` and `RouteApi::register_routing_process` gain a defaulted `std::vector<RouteProto> redist_sources` | the redistribution filter the standalone FIB has no matrix to compute; empty means "no redistribution", so an existing caller stops receiving interrupts it never asked for |
| `RoutingProcess` (ip) gains `redist_sources` and `redistributes_from` | same |
| `CoreSetup` gains `bool record_history` | the per-update history vectors are opt-in |
| `RoutingCore` gains `stat_handles` | the six statistics are registered once |
| `Deviations` gains `fix_empty_update_hop_list` | 22.22 |
| `PolicyEngine::ConfigError` gains `RouteMapNextLoop` | 22.23 |
| `interpret_metric_cell(RouteProto, double)` added | a vendor-matrix cell that is not a sentinel is a metric |
| `Prefix::contains_address(const Address&)` added | the family-generic containment test the re-checks need |
| **`LogKind::InvalidRoutingTable` removed** | the real model has one log writer for the recursive lookup's two exits, and a rejected insertion writes no entry at all (spec 20). Use `LogKind::RecursiveLookupLoop` |

## The control-plane process's in-memory history

`RoutingCore` keeps the table's statistic writes, log entries, recoverable errors and convergence
stamps in four vectors. They are a test convenience, not a result sink — the authoritative ones are
`op_stat_write`, `op_sim_error` and the results module — and they grow once per route update with
nothing trimming them, so they are filled only when `CoreSetup::record_history` is set. The test
fixtures set it; a simulation run leaves it off. The bounded configuration-time entries (the
`Default Gateway` warning, a missing routing process, an unparsable static route, the exports and
the wake-ups) are recorded either way.

## Open items

* **IPv6 is structural, not complete.** Both trees exist and the add/delete/lookup/redistribute
  paths are family-generic, but only the differences spec 26.11 verifies are reproduced (no gateway
  of last resort, no default candidates, 128-bit keys). Anything else about IPv6 in the routing core
  is unverified in the spec and unimplemented here.
* **VRFs are out of scope** (spec 26.12). `TableConfig::vrf` only short-circuits the
  resolved/unresolved checks and the default-route branches, as the spec's branch conditions say.
* **The vendor/OS default-metric matrix is empty.** Its dimensions, protocol enumeration and
  sentinels are implemented and tested; every cell lives in a data file that is not part of the
  studied library (spec 26.1), so the fallback answers "no redistribution" until a caller loads one.
* **The per-pair `Route Filter` prefix list is stored but not applied by the core**, because the
  spec could not find its application site and reads it as each protocol's own job (spec 26.4).
* **`Administrative Weight (Prefix)` is not implemented** (spec 22.7, 26.3): the table stores
  whatever distance the protocol passes in, and the per-prefix override's column names and matching
  rule are unknown.
* **The export is in-memory.** `export_forwarding_table` builds the table and `to_text` renders it;
  nothing writes an OT file, because the reference simulator's own file layout has never been
  observed (see `sim/HANDOFF.md`). `parse_text` reads back what `to_text` writes, which is what the
  import tests use.
* **The classful "fast address" conversion is a callback with no default.** Spec 26.9 could not
  determine which destinations the real conversion accepts, so a node that wants the classful
  promotion path must install a converter; without one, only EIGRP's exempt path promotes.
* `ip_rte_slot` models the buffers' arrival accounting but not the per-slot CPU service time; the
  forwarding-rate and memory-size attributes of each slot are carried in `SlotInfo` and read, and
  the backplane hand-off of 17.5 is complete.
