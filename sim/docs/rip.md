# `rip` — RIP (RFC 1058 / RFC 2453) as the process model `rip_v3`

> **Known disagreements with the reference live in [`reference-findings.md`](reference-findings.md).**
> That register is the list this document defers to: an entry there is open until a pull request
> closes it, and a machine-checked test keeps the declared count honest. Anything this document
> says that the register contradicts, the register wins.

Library `netlab_rip`, namespace `netlab::rip`, module `sim/modules/rip`.

The behaviour specification is [`spec-rip.md`](spec-rip.md), written from a clean-room study of the
real OPNET 14.5 standard model library. Every section number quoted below is a section of that
file. Nothing here is copied from OPNET sources, headers, model files or documentation.

## What is a process and what is not

RIP is **one** process model. There is no child process per interface and no child per neighbour:
`rip_v3` owns every interface, every route and every timer of the node (spec 1). The only child it
would ever create is `rip_ng` (IPv6), which belongs to a later wave (spec 17); the two state
variables and the two forwarding sites it needs exist already and are unreachable.

| Process model | Role |
|---|---|
| `rip_v3` (`RipV3`) | the whole of RIP: attribute parsing, the route table, all four timers, output and input processing, redistribution, failure and recovery, the statistics and the log sites |

The transport below it is **not** ours: the `udp` module's `rip_udp_v3` is the UDP socket layer RIP
binds port 520 on, and `ip_encap_v4` and `ip_dispatch` of the `ip` module are the layers below that
(spec 19.2). A RIP router node is therefore

```
rip (rip_v3) --> udp (rip_udp_v3) --> ip_encap (ip_encap_v4) --> ip (ip_dispatch)
```

with a stream pair between each neighbouring pair. RIP **discovers** the UDP module and both stream
indices through the process registry, never from a constant (spec 1), so a node model may be
rewired without touching RIP.

## Headers

| Header | Contents |
|---|---|
| `constants.hpp` | the constants and enumerations of spec 2, the statistic names of 15, the log sites of 16.1, the simulation attributes and shipped defaults of 14.4, and the two fidelity switches of 18.12 |
| `formats.hpp` | `rip_message2`, the route-update set and its codec, and the message-size arithmetic of spec 6 |
| `table.hpp` | the route table plus every decision rule of spec 8, 10.2 and 10.3 as a pure function |
| `attributes.hpp` | every attribute name, symbol map and default of spec 14, with a writer and a reader |
| `rip_v3.hpp` | the process model, its state (`RipState`, `ProcessParams`, `IfaceRec`), the test hooks and the per-network globals |

## The model in one page

* **12 states, 21 transitions** (spec 3), in the reference's evaluation order, with `import_rte_table`
  deliberately left without a transition: once RIP enters it the state is terminal. Every
  transition has an empty action, because all the work is in the state executives.
* **Timers** (spec 9): the regular update (`Update Interval`, default 30 s, **no jitter** — routers
  are de-synchronised only by their random `Start Time`), the triggered update (uniform(1, 5) s,
  at most one pending, which is the whole of the model's "holddown"), the route-invalid timer
  (`Route Invalid`, 180 s) and the flush timer (`Flush` − `Route Invalid` = **60 s** by default,
  not the RFC's 120).
* **Simulation efficiency is the shipped default** (spec 14.4): `RIP Sim Efficiency` = `Enabled`
  and `RIP Stop Time` = 65 s, which sets both route timers to 1e100 and stops the update chain.
  Every timing test of spec 20 sets it to `Disabled` first, and so must any scenario that wants
  ageing or steady-state update traffic.
* **Metrics** (spec 8.2): `min(advertised + cost(receiving interface), 16)`. The cost is applied by
  the **receiver**, not by the sender, so an asymmetric `Cost` gives asymmetric metrics.
* **One entry and one next hop per prefix** (spec 8.3). There is no equal-cost multipath inside
  RIP; an equal-metric alternative is adopted only through the RFC 1058 half-timeout heuristic.
* **Output** (spec 10): one message per *address range*, split horizon or poison reverse per
  interface, auto-summary at a major-network boundary, 25 entries per message, and a RIPv1
  compatibility copy when `Send Version` is `Version1&2` and `Send Style` is
  `Broadcast & Multicast`. A message with no entries is never sent.
* **Input** (spec 11): the acceptance gate (receiving interface, not one of our own addresses,
  source port 520), the version filter on entry 0's version, then the entry loop with its three
  cases. A Request is counted and dropped; RIP never generates one.
* **Redistribution in** (spec 12) arrives as IP's process interrupt with code −100 carrying an
  `ip_ext_route` ICI. **Redistribution out** needs nothing: installing into the FIB with
  `proto = rip` is what makes RIP's routes visible to the other protocols' sinks.
* **Failure and recovery** (spec 13) arrive as IP's observer interrupts (codes −9001..−9004); RIP
  subscribes in `init_rte_table` and unsubscribes in `import_rte_table`, which is where the
  reference enables and disables its kernel failure interrupts.

## Determinism

* RIP draws randomness exactly twice: one `Start Time` outcome per routing instance during
  initialisation, and one delay per *scheduled* triggered update. Both come from the RIP process's
  own stream through `op_dist_*`, and the draw happens before the stop-time test, which is
  observable in the stream and is copied (spec 19.7).
* Every loop that can reach a result is index-ordered: interfaces by ascending interface-table
  index, route entries by the prefix tree's (network, length) order, routing instances by
  ascending index. The interface-name lookup table is a `std::map`.
* Nothing is keyed by a pointer. The event state a timer carries is a slab record addressed by
  index, and the route it names travels as a prefix, not as a pointer — so a cancelled timer
  releases its record without `op_ev_state`, and no address can influence a result.
* The per-network globals (`RipGlobals`) keep their offending modules sorted and the one log entry
  they write names no node, so which node reaches the check first cannot change the result.
* Acceptance test 67 digests a scenario with three routers, a scripted neighbour, a route
  injector, a node failure and recovery and a link failure and recovery, and asserts a
  byte-identical digest for 1/2/4 partitions and 1/2/4/8 threads.

## Deliberate divergences from the reference

Each one is a defect of the original that this implementation fixes; spec 18.12 lists them all.
The two that are observable in a scenario's results are switchable, so a test can assert both
behaviours and the divergence stays visible (`Deviations`, written into the module's attributes by
`apply_config`).

| Switch / fix | Spec | What the reference does |
|---|---|---|
| `opnet rip install mask` | 18.12a | hands IP the classful default mask of the destination when the FIB asks RIP to re-install a route, so a re-installed subnet route gets the wrong prefix length |
| `opnet rip redist withdraw` | 18.12c | sets `garbage_collection_started` on a redistribution withdrawal but schedules no flush timer and leaves IP's entry alone, so the poisoned route is advertised with metric 16 for ever |
| (not switchable) | 18.12b | dereferences the looked-up entry in the install hook without a null check |
| (not switchable) | 18.12d | computes the RIPv1 mask of the response loop's redistributed-route branch from a pointer that is always nil, so such a route can only ever be displaced at its classful prefix length |
| (not switchable) | 18.2, 18.12h | leaks a received Request and a datagram that arrives while the process is parked in `idle` |
| (not switchable) | 18.12i | treats *any* self-interrupt code that is not an output code as a route timer, and then dereferences whatever event state it carries |
| (not switchable) | 18.12k | hands a datagram from UDP port 521 to the RIPng child without testing whether a child exists |
| (not switchable) | 18.12l | frees the response loop's per-entry mask on one branch only, where for a RIPv2 update it belongs to the received update set |
| (not switchable) | 18.12g, 18.12m | reads the results and low-level log limits from the configuration attribute's value, and declares none of the four |
| (not switchable) | 18.12e | compares against the raw advertised metric in the redistributed-route branch — **kept**, because it is observable, and documented in the test |

The second wave of fixes — the eight defects the three independent reviews of this module found,
spec 18.12n-s and 18.14 — is not switchable: three of them were undefined behaviour or a data
race, four were divergences from the reference that nobody had chosen, and the rest were counting
or validation errors. Spec 18.14 has the list.

| Fix | Spec | What it was |
|---|---|---|
| saturating metric arithmetic + the 0..16 range check on decode | 18.12n | signed-integer overflow on the ordinary receive path, and a negative metric that won every comparison |
| a learned metric floored at 1 | 18.12o | `Cost` 0 made someone else's subnet a metric-0 "connected" route with no timer |
| the small-flush entry accumulated under a lock and written at end-of-simulation | 18.12p | a cross-partition data race, run-to-run attribution and 1 or 2 entries |
| a non-positive `Update Interval` replaced by 30.0 | 18.12q | the documented minimum of 0 livelocked the run |
| `regular_update_schedule` cancels before scheduling | 18.12r | a node recovery left a second regular-update chain running for ever |
| the replacing insert cancels the entry it destroys | 18.12s | a stale route-invalid timer poisoned and then flushed a healthy connected subnet |
| `next_addr` kept on poisoning; the FIB gets the sentinel | 18.14.1 | a RIPv2 poison-reverse advertisement lost the learned gateway |
| the FIB is never touched for a redistributed entry | 18.14.2 | poisoning one created a RIP-owned black hole for a prefix RIP does not own |
| `should_add` probes at RIP's own distance | 18.14.3 | the distance spec 8.7 names had been dropped |
| one convergence event per redistribution withdrawal | 18.14.4 | site 4 of spec 15.3 was counted twice |
| the global convergence duration is unwritten | 18.14.5 | it was N copies of N per-node windows |
| `link_recover` reports a status change for a Disabled interface | 18.14.6 | the triggered update was suppressed |
| the RIPv1 compatibility copy writes `IPC_ADDR_INVALID` | 18.14.7 | it wrote 0.0.0.0, against spec 10.5 |
| the two recovery sites pass the Triggered Extension flag | 18.14.8 | a restored connected route was never `permanent` |

Three further divergences are ours, not fixes of a defect:

* **The version travels in a zero-size pseudo field.** The reference carries `update_version`
  inside a C structure that the packet format does not describe (spec 6.1/6.2: the version is not
  on the wire and the 24-bit `header` field is never written). Our packets have no hidden
  structure, so `rip_message2` has a fourth field, `update version`, declared with a width of 0
  bits: it adds nothing to the packet's size, the sizes of spec 6.1 hold exactly
  (32 + 160n bits), and the `header` field stays unwritten. The entry blob itself is the
  byte-exact RFC 2453 layout spec 6.2 derives.
* **`update_stop_time` is per node, not per simulation.** The reference shares one value across
  every RIP process of the run, so one node whose `Update Interval` exceeds the stop time raises
  it for all of them. A shared mutable global would be a cross-partition data race and would make
  a node's update times depend on the order the nodes initialised in, so each node keeps its own.
  The two differ only in a scenario that mixes an update interval above the stop time with other
  nodes.
* ~~**The convergence duration is written once, when the simulation ends**, over the window the
  node's own activity spanned, and only into the **local** `RIP.Router Convergence Duration`.
  `RIP.Network Convergence Duration (sec)` is the whole network's window, which only the shared
  helper spec 19.6 asks for can produce, so it is registered and left unwritten rather than filled
  with per-node values (spec 18.14.5). The two **activity** statistics are written at each of the
  four sites of spec 15.3, as the reference does.~~
  **This was wrong on both halves, corrected 2026-12-18 (finding R1).** The shared helper is
  `utilities/oms/oms_routing_convergence.ex.c`, 40 KB of readable source in the reference
  installation, and a faithful implementation of its semantics already exists in this tree at
  `sim/modules/ospf/include/netlab/ospf/convergence.hpp`, with a test. Nothing was ever missing.
  And the reference writes NO sample at a trigger: `oms_routing_convergence_event_trigger` opens a
  cycle and arms a call interrupt at `now + tau`; all three `op_stat_write_t` calls live in
  `_timer_expiry`. So the four sites of spec 15.3 are not "as the reference does" -- the reference
  has one write site, not four. See R1 in `reference-findings.md`.

  **Closed 2026-12-18.** The machinery moved to `sim/modules/ip/include/netlab/ip/convergence.hpp`
  -- where the reference keeps it, one package every routing protocol registers with -- and this
  module now uses it. The four sites of spec 15.3 call `convergence_trigger`, which writes nothing;
  the package's idle timer writes one `Duration` sample and a 1-then-0 `Activity` pair per cycle.
  The end-of-simulation write is gone. **The network-level pair is still unwritten, now on both
  halves:** the reference keeps it in one object shared by every router in the network, which
  `sim/CONTRACT.md`'s determinism rule does not let us copy directly. The claim that the Activity
  half was written "as the reference does" was the other half of R1.
* **The entry blob follows the RFC where the reference has no wire format.** The Next Hop slot
  carries RFC 2453's 0.0.0.0 sentinel instead of `IPC_ADDR_INVALID` (the codec translates both
  ways, so the sentinel is what the model sees and the round trip is exact), and the metric is
  range-checked to 0..16 on decode. Spec 6.2 records both.
* **`RipState::logs` and `RipState::sent` are off by default.** They are read by nothing but the
  tests, and a node of a real scenario would retain a copy of every message it ever sent, so
  `RipHooks::record_history` defaults to false and the test harness sets it. Nothing else about
  the module changes with the flag: the counters, the RNG-draw vectors and the FSM are the same.

## Tests

`netlab_rip_tests`, 103 cases. The acceptance tests of spec 20 are named after their numbers.

| File | Covers |
|---|---|
| `test_formats.cpp` | the packet format, the codec and the sizes (10, 11, 12, 14) |
| `test_table.cpp` | every pure decision rule (29-31, 40-44, 54's preference order) |
| `test_attributes.cpp` | the attributes and the initialisation paths (0-6, 9, 68, 69) |
| `test_timers.cpp` | the four timers (15-21, 64, 65) |
| `test_output.cpp` | output processing (12, 13, 29-38, 47-51 including 49, the unconnected interface) |
| `test_input.cpp` | input processing (25-28, 39, 44-46) |
| `test_redist.cpp` | redistribution (52-55, 66) |
| `test_failure.cpp` | failure and recovery (56-59) and the install hook of spec 8.9 |
| `test_convergence.cpp` | the real topologies S1 and S2 (22, 23, 24) |
| `test_determinism.cpp` | the determinism digest (67) |
| `test_acceptance.cpp` | the rest (7, 8, 10, 11, 14, 60-63, the log handles) |
| `test_hardening.cpp` | the regression cases for spec 18.12n-s and 18.14 — one per defect the three reviews found |

`tests/ripnet.hpp` builds the nodes and the two standard topologies, and carries three stubs: a
scripted RIP neighbour (`rip_test_peer`) that injects exactly the updates a test wants, a route
injector (`rip_test_injector`) that installs or withdraws another protocol's route at a scheduled
time, and the hosts that terminate the outer links — without them IP reports a router's outer
interface as Unconnected and RIP disables it.

Two facts about the harness are properties of a node model, not of the test:

* **Module creation order matters.** A module's events at one simulation instant are ordered by its
  objid, so `udp` is created before `ip`: UDP's own initialisation (a self interrupt at t = 0) then
  runs before IP's wake-up phases reach RIP with the CREATE_PORT command.
* **A stub whose `init` state is unforced swallows its first scheduled interrupt** in the
  transition out of `init`. Both stubs' `init` states are forced for that reason. RIP's own `init`
  is unforced by design: it waits for IP's notification.

## What the module needed from the other modules

Two minimal changes, each in its own commit with its own test:

* `fix(ip): RouteApi exposes Passive RIP Routing` — IP wakes a routing protocol on a passive-RIP
  host as well as on a gateway, and RIP's gateway test is "gateway or passive RIP" (spec 4.6), but
  `RouteApi` published only `is_gateway()`.
* `fix(ip): ip_encap accepts an encapsulation request with text addresses` — `rip_udp_v3` fills the
  inet form of the request ICI, whose addresses are canonical text, while `ip_encap_v4` read both
  address fields as int32 only. The two modules of one node could not talk at all: every datagram
  a RIP router handed to UDP reached IP with the destination 0.0.0.0.

## Known gaps

* **No RIPv2 multicast end to end.** A `Version 2` interface sends to 224.0.0.9 with the outgoing
  interface index in the command ICI, and UDP turns that into the multicast port of the
  encapsulation request — but `sim/modules/ip` refuses a multicast datagram from above
  (`spec-ip-icmp.md` 0), so the datagram is dropped there. The send side is tested at the RIP and
  UDP boundary (acceptance 35); RIPv2 *delivery* needs IP's multicast wave. Until then a RIPv2
  scenario must use `Version1&2` with `Broadcast`, which carries version-2 entries to the subnet
  broadcast address.
* **No secondary addresses.** `ip::IfaceConfig` cannot express a secondary address range, so
  acceptance tests 32 and 33 (one message per address range, and the skip rule for a secondary
  range in the same major network) cannot be driven end to end. The rule itself is implemented and
  the per-range loop is exercised by the primary range; the skip condition is not covered by a
  test that could fail.
* **No ACL, prefix-list or route-map filtering.** Spec 10.6, 11.4 and 12.1 degrade to "no filter
  configured", which is the default. `Route Filters`, `Routing Policies` and the per-protocol
  `Route Map / Route Policy` round-trip through the attribute tree and are not read. The
  route-map match and alter callbacks of spec 12.1 have no registration point in `ip.md` yet.
* **No VRFs.** One routing instance, named `Global`; a process row naming any other instance is
  reported through the Neighbor Modules log and skipped (spec 1.1).
* **No RIPng.** Spec 17 is a shape sketch for the IPv6 wave. `rip_v3` keeps the child handle, the
  created flag and both forwarding sites, and destroys a datagram from port 521 when there is no
  child.
* **No OT (forwarding-table) export.** Spec 15.4 is documented and not implemented; our
  equivalent would be a `results` table write.
* **No per-prefix administrative distance.** `Administrative Weight (Prefix)` round-trips and is
  not applied (the same gap `rtesupport` records).
* **`Default Information Originate`, `Network Information`, `Offset Lists`, `Holddown`,
  `Address Family`, the per-protocol `Route Filter`, and the interface `Name` and `Status`** are
  declared with their defaults and read by nothing — which is exactly what spec 14.2/14.3 say the
  reference does with them.
* **The vendor/OS default-metric matrix is empty** (as in `rtesupport`), so a redistribution row
  with neither its own `Metric` nor a `Default Metric` is skipped.
* **The far-end node test of link recovery is a hook.** Spec 13.4 refuses a link recovery while a
  node at the far end of the link is down. Our process engine has no link objects and no way to
  ask whether another node is enabled, so `RipHooks::peer_up` decides; the default accepts.
  Acceptance test 59 drives both answers.
* **`rte_entry_update`'s two arms are not distinguishable in a test.** Spec 8.7's `should_add`
  probe decides between the in-place update and the delete-and-re-add. The distance-aware probe
  (spec 18.14.3) sends a prefix another protocol owns down the second arm, as the reference does,
  but in this port both arms end with the same route table and the same FIB entry whenever the
  stored and advertised masks agree, so `test_hardening.cpp`'s case pins the outcome rather than
  the arm. A case that separates them needs the masks to differ as well.
* **The import suppression of spec 8.6 is unreachable from the FSM.** The guard that keeps the
  change flag clear while the forwarding table is being imported cannot be reached through the two
  transition conditions of spec 3.1 — in the reference either (spec 22.13). Acceptance 7 exercises
  it by setting the flag after initialisation and reloading the table through a `Clear Route Table`
  recovery.
* **No reference capture _of the acceptance tests_.** No number in the acceptance tests here has
  been compared against a run of the real simulator (spec 21.1); they are all derived from the
  specification. The module as a whole *has* been compared now - see "Validation against the
  reference simulator" below - but that comparison is a validation case, not these tests.

## Validation against the reference simulator (2026-12-10)

Case `rip-convergence`, 60 seeds a side: five pure serial routers in a line, RIP on every
connected interface with the reference model's own defaults, link 2 broken at 60 s. Verdict
**72 pass, 0 fail, 0 inconclusive**. The full argument is
`sim/validation/cases/rip-convergence.md`; what matters here is what it says about this module.

**What agreed, exactly.** All 60 forwarding-table metrics - five routers x four prefixes x three
snapshots - are identical on both sides, on every seed, including every "no route" after the
partition. So this port agrees with the reference on: the hop count it installs for every prefix;
that a failed interface's own connected route leaves the forwarding table; that the learned routes
on the far side of a partition are poisoned and flushed rather than left to age out; and that the
break is not over-propagated (the two multi-hop routes that should survive on the far side of the
break do survive, at the metric they had).

The third snapshot - read at 95 s, while the poisoned routes are still held - is what makes the
re-convergence itself comparable, because the final table has already thrown the evidence away.
Both simulators show the same thing there, and it is an asymmetry worth naming: a router that
**hears** about the break holds the prefix at metric 16 for the route timeout and only then
drops it, while the two routers that own an end of the dead link **detected** the failure
themselves and deleted everything they had learned through that interface without poisoning
their own tables. Twenty of the sixty metrics say that, and they say it on both sides.

The update traffic agreed exactly too - 99.2 bit/s sent and 70.4 bit/s delivered, and message
counts of 6, 12, 12 sent and 6, 6 received - which pins three things together: the message size
rule (32 + 160 x entries bits), that split horizon with poison reverse puts **every** route table
entry in the message rather than omitting the ones learned on the outgoing interface, and that a
failed interface keeps sourcing updates onto a dead wire (spec 13.3). Any of the three being wrong
would move the bits/s figure.

### R-V1. Our convergence-time distribution is narrower than theirs (CLOSED 2026-12-10: not reproducible)

**The original claim, and it was wrong.** Over the case's first 20 seeds our standard deviation of
the per-router convergence time was smaller than the reference's at all five routers (ratios 0.60,
0.85, 0.65, 0.75, 0.93), which five-of-five made hard to dismiss. The reference sample it was
measured against turned out to be a **seed lattice**: that capture's seed list was an arithmetic
progression and the reference's seeding is affine in the seed, so its twenty start-time draws were
an arithmetic progression modulo the uniform(5, 10) support rather than a sample of it
(`sim/docs/validation.md` section 12.1 measures this).

**Re-measured properly.** The reference was re-captured over a structureless, pre-declared seed
list, 60 runs a side:

| router | reference sd (n=60) | our sd (n=60) | ours / theirs | our sd (n=1000) |
|---|---|---|---|---|
| `r0` | 2.683 | 2.650 | 0.99 | 2.611 |
| `r1` | 1.876 | 1.961 | 1.05 | 1.964 |
| `r2` | 1.034 | 1.277 | 1.24 | 1.130 |
| `r3` | 1.784 | 1.964 | 1.10 | 1.956 |
| `r4` | 2.517 | 2.838 | 1.13 | 2.550 |

Ours is now the **larger** spread at four of the five, the one variance ratio near significance is
`r2`'s 1.52 (F(59,59), p about 0.06) and it points the other way, and our own spread is pinned to
4 % by 1000 runs. The 5-of-5 pattern does not survive a reference sample that is a sample. Closed.

**The means, which is what is left of it, and they agree too.** The 60-versus-60 comparison shows
all five of our means 0.20 to 0.58 s *below* theirs, which looks like the same kind of pattern -
but our own 1000-run estimate shows that it is our 60-run sample that sits low (the five numbers
of one run share that run's five start draws, so one fluctuation moves all five). Against the
1000-run estimate the reference's 60-run means are:

| router | reference mean (n=60) | ours (n=1000) | difference | reference se | in se |
|---|---|---|---|---|---|
| `r0` | 12.303 | 12.303 | +0.000 | 0.346 | 0.0 |
| `r1` | 9.754 | 9.727 | +0.027 | 0.242 | 0.1 |
| `r2` | 8.559 | 8.371 | +0.188 | 0.134 | 1.4 |
| `r3` | 10.164 | 9.741 | +0.423 | 0.230 | 1.8 |
| `r4` | 12.680 | 12.318 | +0.362 | 0.325 | 1.1 |

Nothing above 1.8 standard errors. Two further checks of the same data, because "no disagreement
detected" is worth as much as the checks behind it:

* **the closed form.** `r2`'s convergence time is the maximum of the two neighbours' uniform(5, 10)
  start draws - mean 25/3 = 8.3333 s, sd 1.1785 - because its two RIP routes are one hop each and
  the reference's install lag was measured at +0.00012 s (n = 40, worst 0.00054 s). Ours over 1000
  runs: 8.3709 (+1.05 se), sd 1.130 (ratio 0.96). The reference over 60: 8.559 (+1.69 se), sd
  1.034. Both sides agree with theory;
* **the symmetry.** The pre-break line is symmetric under i -> 4-i, so `r4 - r0` and `r3 - r1`
  must have mean zero. Ours, paired per run over 1000 runs: +0.015 (t = 0.12) and +0.014
  (t = 0.16). Theirs over 60: +0.378 (t = 0.90) and +0.411 (t = 1.49). Our model is symmetric to
  15 ms; theirs is consistent with symmetry at the resolution 60 runs give.

**What would still be worth measuring.** `r2`'s variance ratio of 1.52 is the only number in this
issue that has not settled, and it needs reference runs rather than argument: 240 of them would
pin the reference's `r2` spread to 5 %, at about four minutes of VM time. Until then the honest
statement is the one above - no difference in the convergence-time distribution is established at
the resolution this case has.

### R-V2. A poisoned route keeps its original install time on our side (open)

**MEASURED 2026-12-10**, and it is the reason the case compares the re-convergence *table* but
not the re-convergence *time*.

When a triggered update arrives carrying metric 16 for a prefix a router already holds, the
reference treats the replacement as a new install and **re-stamps** the forwarding table's
`InsertTime`. Our FIB updates the entry in place and keeps the stamp of the original install.
Re-measured on the current capture (seed 1415, the case's first seed; the reading is the latest
install time over the router's RIP rows, which at the 95 s snapshot are the poisoned ones):

| router | reference, 95 s table | ours, 95 s reading | ours, 50 s reading |
|---|---|---|---|
| `r0` | **61.477 s** | 17.158894420143998 | 17.158894420143998 |
| `r3` | **61.005 s** | 12.820814518005999 | 12.820814518005999 |
| `r4` | **64.355 s** | 17.116661432632998 | 17.116661432632998 |

Theirs is the instant the news arrived (the break plus one triggered-update delay per hop); ours
is byte-identical to its own pre-break value. Our side's figures come from
`netlab-validate run-stats rip-convergence --seed 1415`, which prints the runner's derived values
- the only CLI path that shows a value the case publishes but deliberately does not compare.

Both sides agree on the metric. They disagree on what the install time of a *changed* route
means: theirs answers "when did this entry last change", ours answers "when did this prefix first
enter the table". Each is self-consistent; they are not the same quantity.

**What it costs.** The reference's number is exactly the re-convergence instant - the moment the
news reached that router - and over the case's 60 seeds it is a clean measurement of the
propagation (the first capture's 20 seeds are in brackets, as an independent repeat):

| router | hops from the break | measured mean | measured sd | theory (sum of *h* uniform(1, 5) draws) |
|---|---|---|---|---|
| `r0` | 1 | 62.848 s (63.047) | 1.172 (1.206) | 63.000, sd 1.155 |
| `r3` | 1 | 62.954 s (63.050) | 1.154 (1.117) | 63.000, sd 1.155 |
| `r4` | 2 | 65.726 s (65.691) | 1.425 (1.665) | 66.000, sd 1.633 |

**At one hop the delay distribution is identified**: both means are inside 1.1 standard errors of
the closed form, both standard deviations inside 2 % of it, and the 160 one-hop draws of
the two captures (two routers x eighty seeds) span [1.005, 4.978] s without once leaving the support. The reference's shipped triggered-update delay
**is** uniform(1, 5) s with one independent draw per hop - until now a default this spec asserted
and no case had checked.

**At two hops it is consistent with the sum of two such draws, and not more than that.** `r4`'s
mean is 0.274 s below the prediction over 60 runs (1.5 standard errors) and was 0.309 s below it
over the first capture's 20 (0.8 se), and its standard deviation is 13 % below the triangular's.
Neither gap is significant and both point the same way, so the per-hop independence of the SECOND
draw is not established. What would settle it is a longer line: in a six-router scenario a router
sits three hops from the break, where a per-hop deficit of 0.1-0.3 s appears at three times the
size. That is one EMA run plus twenty simulations, and it is the next measurement this issue
wants; it is deliberately not folded into `rip-convergence`, whose 180 captured runs are of the
five-router line.

Our side cannot produce the matching number at all, because our column does not record that
event, so the harness compares the poisoned *metrics* (exact, and they agree) and leaves the
timing out. Comparing a re-stamped time against an original one would be comparing two
definitions.

**Which behaviour is right is not obvious, and that is why it is open.** Re-stamping loses the age
of the prefix, which is what a route-timeout implementation needs; not re-stamping loses the age
of the *entry*, which is what an operator reading a forwarding table expects. For 1:1 parity the
reference's choice is the one to match, and matching it means giving `ip::RouteEntry` a
last-changed time rather than redefining `insert_time` - nothing else in the FIB should start
meaning something different. It is deliberately **not** fixed here: this case was built to find
disagreements, and tuning our model the moment one appears would destroy the evidence.

**What it does not touch.** Nothing about the converged result. The 60 exact metrics rule out any
difference in *what* each router learns, before the break, during it and after it; R-V2 is purely
about the timestamp a changed entry carries. It also does not affect R-V1's numbers, which are
read from the pre-break table where no route has been poisoned and the two definitions coincide -
and R-V1 is closed on other grounds anyway.

### What this case does NOT test about RIP

Version 2 and its masks, authentication, the interaction with other protocols through
administrative distance, redistribution, a topology with equal-cost alternatives (a line has one
path per prefix, which is deliberate - it removes tie-breaking as an explanation for any
disagreement), route aging without a link failure, and the count-to-infinity behaviour a loop
would produce. Each needs its own case.

### `state_vars` describes our own state (2026-12-17)

This module's `FsmDef::state_vars` (and `temp_vars`) list the members its own classes declare, in
our names and our C++ types — not the reference's state-variable block, which is C in the
reference's header types and identifiers. `sim/CONTRACT.md`'s clean-room rule enumerates what may
be taken from the installation and a declaration is not on that list. The convention is in
`sim/docs/model-authoring.md`; the change and what it was measured against are in
`sim/docs/validation.md` section 28.
