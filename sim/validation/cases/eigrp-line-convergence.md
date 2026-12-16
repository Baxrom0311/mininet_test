# Case specification: `eigrp-line-convergence`

**This file is a specification, not case notes.** Every other file in this directory is the long
form of a case that exists: a `ValidationCase` in `sim/modules/validate/src/cases.cpp`, a runner, an
`analytic.ref` and - for all eleven - an `opnet.ref`. None of those exists for `eigrp`. This file
says what the case *will* be, in enough detail that the scenario can be built on both sides and
that the numbers it would produce can be argued about before any of them is measured.

Status: **specified, not yet measured.** No reference data exists. Nothing in this file is a
measurement of either simulator; the parameters, the bands and their derivations are declared here
so that the history shows the order, which is the rule `sim/docs/validation.md` section 8 step 5
states for a seed list and which this project applies to a band as well.

**Clean room.** Everything said below about the reference simulator is a statement about statistic
names, attribute names, process-model counts and file kinds - facts - established by reading the
read-only installation at `/home/user/opnet_std/std/`. No source text, comment or documentation
prose of that installation is reproduced here or anywhere under `sim/`.

---

## 1. What the case is

Five routers in a line, one EIGRP autonomous system, EIGRP enabled on every connected interface,
one link broken part-way through the run. It is deliberately the **same topology as
`rip-convergence`**, for one reason: that case is the project's most thoroughly argued routing
comparison, its line of five is already justified (section "Every parameter" of
`rip-convergence.md` - five is the smallest line in which a break leaves a multi-hop route standing
on both sides of the partition), and reusing it means the two routing protocols differ in the
comparison by the protocol and by nothing else.

What makes EIGRP the *right* second routing-protocol case rather than the third or the fourth is
measured and not a preference: **EIGRP is very nearly deterministic on both sides**. The protocol
draws exactly one random number, on each side, and it is a jitter of at most 1e-5 s added to each
AS's start time. `sim/docs/eigrp.md` and the specification's section 3.5.5.7 both state that this
is the only randomness in the protocol, and the reference's `eigrp.pr.c` has the one matching draw.
So every compared number here is exact or nearly so, which puts this case in the same class as
`eth-coax-bus-csmacd` and `ip-forward-chain` rather than in `ospf-convergence`'s - a disagreement
would be a modelling difference and not noise.

That cuts both ways and the case must say so in its own `description`: **a seed sample with sd = 0
is indistinguishable from a capture in which the seed never reached the simulator.** `rip-convergence`
earned the right to read sd = 0 as determinism because two of its statistics are distributions and
move with the seed; this case has no such control. It therefore adds one: the per-AS start-time
jitter is within 1e-5 s on both sides, so a *deliberately* seed-sensitive quantity is created by
setting `Start Time` to `uniform (5, 10)` on both sides, exactly as `ospf-convergence` does, and the
case's convergence instant is then a real distribution with a real spread. Without that, a green
report would be evidence of nothing.

## 2. Why this case can almost be written today, and what is missing

Of the nine modules with no comparison case, `eigrp` is the best placed, and the gap is mechanical
rather than structural:

| what exists | where |
|---|---|
| both reference process models, `eigrp` (root) and `eigrp_as` (child), and the one message format | `sim/modules/eigrp/` |
| a real topology over the **real `ip` module** - each router has `ip`, `ip_encap` and one `eigrp` processor, wired by packet streams between the `ip` modules | `sim/modules/eigrp/tests/eigrpnet.hpp` (`netlab::eigrp::testing::Topology`) |
| a real attribute path: `register_models`, `apply_config`, `read_config` | `sim/modules/eigrp/include/netlab/eigrp/processes.hpp` |
| simulation attributes genuinely set on the `Network` and read back through the `op_ima_sim_attr_*` layer, so `EIGRP Sim Efficiency`, `EIGRP Stop Time` and `IP Routing Table Export/Import` are settable exactly as the reference's are | `sim/modules/eigrp/src/attributes.cpp` |
| the `ip` change EIGRP needed - a datagram to 224.0.0.0/24 is delivered up rather than dropped, and `ip_encap` takes the outgoing interface from `multicast_major_port` for such a destination | already merged in `sim/modules/ip` |

Four things have to be added, none of them a model change:

1. `netlab_eigrp` on the link line of `sim/modules/validate/CMakeLists.txt` (today: ethernet, ip,
   tcp, udp, apps, rip, ospf, netaddr).
2. `case_eigrp_line_convergence.{cpp,hpp}` with a runner registered in `builtin_runners()`, built
   the way `case_rip_convergence.cpp` builds its chain - `ip::register_models` + `add_proc` +
   `apply_config` - with the shape lifted from `eigrpnet.hpp`. The test fixture is header-only
   inside the test target and is **not** to be included from `src/`; the case rebuilds the
   topology, which is also what keeps a test fixture free to change.
3. The case registered in `cases.cpp`, and `--require-pass` in
   `sim/modules/validate/CMakeLists.txt` raised by the number of statistics it adds.
4. An EMA generator `nleigrp.em.c` beside `nlrip.em.c` in `~/netlab-oracles/opnet/ema/`, outside
   this repository.

Until 1-3 exist the case ships with `state = CaseState::Pending` and
`blocked_by = "netlab_validate does not link netlab_eigrp and no runner is registered"`, which is
the mechanism `sim/docs/validation.md` section 8 keeps for exactly this.

## 3. The topology and configuration, parameter by parameter

| parameter | our side | reference side | why they correspond |
|---|---|---|---|
| routers | `routers` 5, named `r0`..`r4` | 5 `slip8_gtwy_adv` nodes | the `rip-convergence` argument, unchanged: the smallest line in which a break leaves a multi-hop route standing on both sides. `slip8_gtwy_adv` is verified to instantiate an `eigrp` module; the install ships no non-`_adv` variant |
| topology | one stream pair per link between the `ip` modules | 4 `PPP_DS3` duplex point-to-point links | a line: one path per prefix, so a converged metric has no equal-cost tie to hide a disagreement behind |
| link rate | `link_rate_bps` 44736000 | `data rate` 44736000 | the DS3 rate, set explicitly on both so neither side runs an unstated default. **Unlike RIP's, this one is not decoration**: EIGRP's composite metric takes bandwidth as K1's term, so the link rate is an input to every compared metric |
| link delay | `link_delay_s` 0 | `delay` 0, set **numerically** | the reference's point-to-point `delay` may be the symbol `Distance Based`, which would make the nodes' grid positions the propagation delay. Set to 0 it cannot, and the geometry of the reference scenario is then decoration |
| addressing | `192.0.(k-1).0/24` on link *k* | IP auto-addressing | the same **measured** fact `rip-convergence` paid for: the reference numbers its links from zero in creation order, so its first link is `192.0.0.0/24`. If the two sides disagree here a prefix names a different link on each and the whole table comparison is void |
| interface names | `IF0` / `IF1` | `IF0` / `IF1` | so a route's outgoing interface needs no translation table |
| AS number | one AS, 100 | `EIGRP Parameters` AS 100 on every node | one AS: the per-AS statistics then carry index 0 on both sides and no index mapping is needed. Our indices are positions in the address-family rows, **not** AS numbers |
| `Auto Summary` | **off** | **off** | the addressing above crosses no class boundary at /24 inside 192.0.0.0/16, but auto-summary would summarise to 192.0.0.0/24-per-classful-network and change every metric and every table row. It is off on both sides and declared, not defaulted |
| metric K values | K1 = K3 = 1, K2 = K4 = K5 = 0 | the same, set explicitly | the shipped default on both sides, written down so that deviation 19.1 (`opnet_k5_formula`) and 19.2 (`opnet_all_zero_k_test`) are **out of reach**: both only differ when K5 != 0 or when K1 = 1 with every other K zero. This is the case choosing an operating point where two known deviations cannot fire, which is the honest way to use them |
| `EIGRP Sim Efficiency` | Disabled (`BgpSetup`-style: `EigrpSetup`, through `apply_config`) | `-"EIGRP Sim Efficiency" 0` | its default is Enabled with `EIGRP Stop Time` = 365 s, and EIGRP then goes silent after it. A run longer than that would come back quiet on the reference side for the same reason `rip-convergence` must disable `RIP Sim Efficiency` |
| `IP Routing Table Export/Import` | n/a - our FIB is read directly | `-"IP Routing Table Export/Import" 1` | a capture preference, not a model parameter: it is what makes every `ip` module write its forwarding table into the run's OT report. `sim/docs/validation.md` section 16 |
| `IP Dynamic Routing Protocol` | n/a | `EIGRP` | a router interface's own `Routing Protocol(s)` default is RIP; this is what turns EIGRP on at all. The symbol is attested in the install's `ip_dispatch` process model |
| `Start Time` | `uniform (5, 10)` s per router | the same distribution attribute | the case's one deliberate source of spread, for the reason in section 1 |
| break | `break_link` 2, `break_time_s` 60 | one `Failure Recovery` controller node, link `l1` (the second created, 0-based) fails at 60 s | a duplex failure takes both interfaces down at the same instant, which is what two `post_iface_event` calls do on our side |
| snapshots | `snapshot_s` 50, `active_snapshot_s` 62, final at `duration_s` | three runs per seed at `-duration 50`, `62`, `330.005` | the OT report is written at the END of the simulation and nowhere else (measured, section 16), so each instant needs its own run. Each shorter run is bit-for-bit the first part of the longest |
| window | `warmup_s` 150.005, `duration_s` 330.005 | `-duration 330.005` | the post-break steady state only. EIGRP in a converged, quiet network sends Hellos and nothing else, so the window's traffic figure is a closed form in the Hello interval; 180 s is 36 Hello intervals on a point-to-point serial interface (5 s), an exact number of them, so the count per interface is exact however the start draws fall. The 5 ms offset keeps both edges off whole seconds and off every Hello instant (those are `start_i + 5k` with `start_i` continuous) |
| `partitions` / `threads` | 2 / 2 | n/a | so the suite gate exercises the parallel engine on this case too, as `mm1-queue` and `udp-app-throughput` do. A line of five IP nodes partitions (`ip-forward-chain` gets four real partitions out of the same shape); the runner must report `RunOutcome::partitions` as what it actually got |
| seeds | 20, pi's decimal blocks 21-40 (continuing `rip-convergence`'s construction, which takes 1-60, and `ptp-link-throughput-delay`'s, which takes 1-10) | the same 20, passed as `-seed` | **not** an arithmetic ladder: the reference's seeding is affine in the seed, so evenly spaced seeds make each router's start draw a rank-1 lattice rather than a sample (section 12.1). Twenty is sized in section 6 below, and is to be re-sized against the first capture's spread before any verdict is read |

### The deviation flags this case fixes, and why each

`sim/modules/eigrp/include/netlab/eigrp/deviations.hpp` carries twenty switchable deviations.
Thirteen of them default to *our* behaviour rather than the reference's, and a comparison that
leaves them at their defaults is not a comparison. The case declares them explicitly. The
operating point is chosen so that most of them **cannot fire**:

| id | flag | this case | why |
|---|---|---|---|
| 19.1, 19.2 | `opnet_k5_formula`, `opnet_all_zero_k_test` | left at our default | unreachable: K5 = 0 and K1 = K3 = 1, so neither branch is taken |
| 19.3 | `opnet_tie_feasibility` | **on** | a line has no RD = FD tie either, but the flag is cheap and the case should not depend on an absence it has not proved |
| 19.4 | `sort_after_update` | **off** | we sort destinations inside a message and the reference does not. With more than one destination per UPDATE the order is observable in nothing this case compares, but the packet *is* different, and a case that compares message counts should not also change the messages |
| 19.12, 19.13, 19.17, 19.18, 19.28, 19.36, 19.38 | the summarisation, redistribution and recovery flags | **on** | 19.18 and 19.38 are reachable here, because the case breaks a link; the other five are not, because nothing is summarised or redistributed. All seven are set rather than argued, so a later topology change cannot quietly re-open them |
| 19.8, 19.9 | `opnet_keep_successor_count_on_dual_complete`, `opnet_stale_query_neighbor` | **on** | DUAL does go active here, at the break; both are reachable |
| 19.5, 19.7, 19.10, 19.11, 19.16, 19.22, 19.25 | | already default to the reference's behaviour | nothing to do. 19.16 (`rfc_external_tlv` off) is the one that keeps the **message sizes** comparable at all, and 19.22 (`reliable_transport` off - one unicast per neighbour, no RTP) is what makes the message *counts* comparable |

The six non-switchable entries (19.6, 19.14, 19.15, 19.30, 19.33) are reference defects with no
useful semantics - uninitialised reads, leaks, aliasing, dead trace hooks - and are always fixed
here. None of them changes a number this case reads.

## 4. The statistics compared, by registered name and dimension

Our side's key is `owner|name|reduction`, where a local series' owner is `<node>.<module>` and the
name is the registered name with `" [<index>]"` appended when the index is not `kStatIndexNone`
(`process::Network::write_results`). The reference side's hierarchical name for a probe that names
a module is `<subnet>.<node>.<module>.<group>.<statistic>` - the five-part form, which is the one
mistake that makes a pattern match nothing (section 13).

**All thirteen of our EIGRP statistic names are attested verbatim** in the installation's `eigrp`
process model and its C body, and in no other file of the install. The install registers **no
fourteenth** name in the `EIGRP.` or `EIGRP AS.` groups: an exhaustive scan for group-prefixed
string literals under its `eigrp/` tree returns exactly our thirteen. That is an unusually clean
starting position for a case - `ptp-link-throughput-delay` had to settle a kernel-composed name by
exporting a summary first, and here there is nothing to settle about the names themselves.

### Compared

| # | our key | reference pattern | dimension | exact? |
|---|---|---|---|---|
| 1 | `r0.eigrp \| EIGRP.Traffic Sent (packets/sec) \| sum-per-time` | `...r0.eigrp.EIGRP.Traffic Sent (packets/sec)` | packets/s | yes |
| 2 | `r2.eigrp \| EIGRP.Traffic Sent (packets/sec) \| sum-per-time` | `...r2.eigrp.EIGRP.Traffic Sent (packets/sec)` | packets/s | yes |
| 3 | `r0.eigrp \| EIGRP.Traffic Received (packets/sec) \| sum-per-time` | `...r0.eigrp.EIGRP.Traffic Received (packets/sec)` | packets/s | yes |
| 4 | `r2.eigrp \| EIGRP.Traffic Received (packets/sec) \| sum-per-time` | `...r2.eigrp.EIGRP.Traffic Received (packets/sec)` | packets/s | yes |
| 5 | `r0.eigrp \| EIGRP.Traffic Sent (bits/sec) \| sum-per-time` | `...r0.eigrp.EIGRP.Traffic Sent (bits/sec)` | bits/s | yes |
| 6 | `r2.eigrp \| EIGRP.Traffic Sent (bits/sec) \| sum-per-time` | `...r2.eigrp.EIGRP.Traffic Sent (bits/sec)` | bits/s | yes |
| 7 | `(global) \| EIGRP.Traffic Sent (bits/sec) \| sum-per-time` | `EIGRP.Traffic Sent (bits/sec)` | bits/s | yes |
| 8 | `r0.eigrp \| EIGRP AS.Routing Table Size [0] \| last` | `...r0.eigrp.EIGRP AS.Routing Table Size` | routes | yes |
| 9 | `r2.eigrp \| EIGRP AS.Routing Table Size [0] \| last` | `...r2.eigrp.EIGRP AS.Routing Table Size` | routes | yes |
| 10 | `r4.eigrp \| EIGRP AS.Routing Table Size [0] \| last` | `...r4.eigrp.EIGRP AS.Routing Table Size` | routes | yes |
| 11-40 | the **forwarding table** of each of the five routers at the three snapshot instants, metric by metric, through the OT routing-table channel | `op_res_to_xml -res <net>-DES-<n>.ot` | hops / composite metric | yes |
| 41-45 | per router, the **latest install time** over the rows EIGRP owns in the final table | the same channel's `InsertTime` column | s | **no** - a distribution |

Two things about the choice of #1-#7 need stating, because they look redundant and are not. `r0` is
an endpoint of the line and has one neighbour; `r2` is the centre and has two, and is also an
endpoint of the broken link. The two differ by a factor of two in Hello volume and by everything in
DUAL behaviour at the break, so a defect in per-interface accounting shows in one and not the other.
#5-#7 add the message **size** to the message count: #1 and #5 are the same transmissions weighted
by bits, so they differ only if a packet's size differs, which is exactly what deviation 19.16
decides. #7 is the global sum over all five routers, and it is in the list as an accounting check -
it must equal the sum of the five local send rates, which no local statistic can assert.

#8-#10 are `last` rather than a rate because the statistic is a level, not a flow. `last` looks at
a sample sitting exactly on `duration` (section 1 of `sim/docs/validation.md`), which is correct
here: the question is the size of the table at the end of the run.

#11-#40 are the strongest evidence a routing comparison can produce and the reason this case is
worth building: a converged forwarding table, read off both simulators, metric for metric, at three
instants. They are not statistics and no probe can collect them; they come through the second
capture channel (section 16), whose rows carry `DestAddr`, `RouteMetric`, `NextHopAddr`,
`NextHopNode`, `OutgoingIfc`, `SrcProto`, `AdminDist` and `InsertTime`. Five routers x four
prefixes x three snapshots is sixty numbers at most; the exact count is whatever the converged
tables hold and is fixed by the case rather than by the capture.

The **active snapshot at 62 s** is this case's equivalent of `rip-convergence`'s poisoned snapshot,
and it is the one that tests DUAL rather than its result. It is deliberately close to the break:
EIGRP's reaction is a query/reply exchange measured in milliseconds on a DS3 line, not RIP's
timer-driven poisoning measured in tens of seconds, so there is no 50-second interval to aim at.
62 s is a guess made before any measurement, and it must be replaced by a measured one: the
procedure is `rip-convergence`'s - run a duration grid on one seed, find the interval in which
every router is in the intermediate state, and pin the chosen instant with an assertion in
`tests/test_cases.cpp` so a later timer change cannot move the snapshot out of it. **If that grid
shows no instant at which all five routers are mid-convergence on every seed, the snapshot is
dropped rather than taken at an instant that means something different per seed.**

### Declared and not compared

| name | why not |
|---|---|
| `EIGRP.Router Convergence Duration`, `EIGRP.Network Convergence Duration` | registered on our side and **never written**. A Duration sample is the *length* of a convergence interval, and only the reference's shared routing-convergence package delimits one; we have no equivalent. The series exist with no samples, deliberately - the module once wrote the current simulation time into them, which made the series a straight line y = x, and that was removed. A reduction over an empty window is an **error** on our side and must stay one, so a compared target here would be an error against a real number |
| `EIGRP.Router Convergence Activity`, `EIGRP.Network Convergence Activity` | these *are* written - one `1.0` per trigger - but what the reference counts under the same name comes from that same package and is not established. `rip-convergence` refused its two convergence statistics for the same reason and the refusal has held up. Note for whoever revisits it: unlike the traffic statistics, the Activity series carries **no 1-then-0 pulse**, so its sample count is the event count and not twice it |
| `EIGRP AS.Traffic Sent/Received (bits/sec)` and `(packets/sec)` | with one AS these carry the same transmissions as #1-#6 under a second name. They are the right thing to compare in a multi-AS case and add nothing here; a case should not inflate its statistic count with the same number twice. (`ptp-link-throughput-delay` keeps two redundant comparisons and says why; the reason there is that each moves under a different defect. These two do not) |
| the reference's `ip`-level convergence series - `Route Table.Forwarding Table Convergence Activity`, `Route Table.Forwarding Table Convergence Duration`, `IP.Network Convergence Activity`, `IP.Network Convergence Duration (sec)` | our `ip` module registers no convergence statistic at all |
| the reference's node-level promotion `eigrp.Routing Table Size` | it is a *node* statistic in group `EIGRP AS` with collection mode `bucket/default total/summary`, not a module registration, and its display string carries a `(sec)` its registered name does not. The module-level series #8-#10 are the same quantity reached the way every other case reaches one |
| anything of IGRP | `igrp.pr.m` is a third reference process model we do not implement; only the shared metric algebra is. The install registers four `IGRP.` names and we register none |

## 5. The bands, and where each number comes from

Nothing here is statistical except #41-#45. The arithmetic:

* **#1-#4, the packet rates**: `EquivalenceBand{.absolute = 1e-9, .relative = 1e-12}`. The suite's
  standing band for a rate that is an exact count divided by an exact window length. The count is
  a whole number of Hellos; the window is 180 s; both are exact in binary, so the quotient is the
  same double on both sides up to one rounding, and 1e-9 is about nine orders above that and nine
  orders below one packet in 180 s (5.6e-3 packets/s). This is the band `ip-forward-chain` and
  `eth-switched-lan` use for the same shape of number.
* **#5-#7, the bit rates**: the same band, for the same reason, with one extra condition attached -
  **deviation 19.16 must be confirmed by a measured packet size before these three are read as a
  verdict.** Message size is where the two implementations could differ without differing in
  behaviour at all, and no band can tell "our Hello is 16 bits shorter" from "our Hello count is
  wrong": #1 and #5 together can, which is why both are in the list. If #1 passes and #5 fails,
  the size is wrong; if both fail by the same ratio, the count is.
* **#8-#10, the table size**: `EquivalenceBand{.absolute = 0.5}`. The statistic is a count of
  routes. Any disagreement at all is at least one whole route, so half a route is the band that
  separates "the same" from "not the same" with nothing in between. This is `tcp-transfer`'s
  convention for a count, and the reason it is 0.5 rather than 0 is that a count arrives as a
  double through two converters.
* **#11-#40, the table metrics**: `EquivalenceBand{.absolute = 1e-9}`, `rip-convergence`'s band for
  the same quantity. A composite metric is an integer in both simulators; the band is numerical
  noise in the conversion and nothing else. These must agree exactly or not at all, which is the
  point of comparing them.
* **#41-#45, the install times**: **no band can be declared before the spread is measured.** The
  honest thing is to say so. `rip-convergence`'s 2.5 s came from its own power bound -
  `t * sqrt(2) * sd / sqrt(n)` at the measured reference spread - and was written down before the
  first capture. Here the spread is generated by a `uniform (5, 10)` start draw propagating through
  a protocol whose own reaction is sub-millisecond, so the sd is expected to be close to the start
  distribution's own 1.44 s and the band close to `4 * sqrt(2) * 1.44 / sqrt(20)` = 1.82 s, i.e.
  **2 s**, with the four standard errors taken from `mm1-queue`'s convention (band = 4 x the
  standard error of the difference of the two means, rounded up). That number is a **prediction and
  not a band**: it is written here so that the first capture either confirms it or replaces it in
  public, and the rule from section 8 step 5 applies - widening it after seeing the verdict is
  forbidden, because the band is the claim.

### What has to be checked before #41-#45 can be compared at all

`rip-convergence` found, and documented as issue R-V2, that the reference re-stamps `InsertTime`
when a triggered update replaces a route with a poisoned copy of itself, while our FIB keeps the
original stamp. EIGRP's reaction to a link failure is not a poisoning but a query/reply, and
whether that path re-stamps on either side is **unknown**. If it turns out that the two sides mean
different things by the column here too, these five comparisons are dropped and the metrics alone
carry the case - which is exactly what `rip-convergence` did, and it still reached 72 agreeing
numbers. The decision belongs to the first capture and must be made from the data, not from this
paragraph.

## 6. How many seeds, and what twenty can decide

For the forty-odd exact numbers the seeds prove that there is no seed on which either side differs,
and twenty is already generous - three would do, and the reason for more is #41-#45.

For those five: at the predicted sd of 1.44 s a twenty-run sample gives a standard error of the
difference of means of `sqrt(2) * 1.44 / sqrt(20)` = 0.455 s, so a 2 s band is decidable only while
the observed difference stays below `2 - t(0.95, 38) * 0.455` = 1.23 s, with the **one-sided**
t of the equivalence test, 1.686 - the convention `rip-convergence`'s own decidability table uses. That is the number to write
down before the capture, as `rip-convergence` learned to: its own 20-run reading hit exactly that
limit at one router and came back inconclusive, and sixty runs fixed it. **If the first capture's
difference at any router exceeds 1.2 s, the answer is more seeds, not a wider band**, and this
paragraph is the record that the choice was anticipated.

## 7. What makes this case inconclusive rather than failing

The distinction matters because a `fail` is a claim about the two simulators and an `inconclusive`
is a claim about the experiment. For this case:

* **Fewer than two replications on either side** - the harness's own rule, and reachable here,
  because a captured reference is written one run per seed.
* **#41-#45 with a difference inside the band but above the decidable limit of section 6.** That is
  the ordinary cost of too few replications and the report says so.
* **A snapshot instant at which not every router is in the same phase on every seed.** If the 62 s
  grid cannot be pinned, the active snapshot is not taken; if it is taken and one seed's routers
  have already converged, the comparison at that instant is comparing two different situations and
  must be reported as inconclusive rather than failed. The guard is an assertion in
  `tests/test_cases.cpp`, not a judgement at read time.
* **A bits/sec disagreement unaccompanied by a packets/sec disagreement**, before deviation 19.16
  has been settled by a measured packet size. The numbers then say the messages differ in size,
  which is a known open question and not a verdict.
* **An export that matches nothing.** `build_reference` refuses a mapping that matches no row, so
  a five-part pattern written with the module missing is a named error and not a silent zero -
  the failure mode that cost the coax case a whole capture.

What would make it **fail**: a metric in any snapshot table that differs, a route count that
differs, or a packet rate outside 1e-9 with the difference test resolving it. Those are statements
about EIGRP and nothing else, which is what the operating point was built for.

## 8. What the case does not test

* **Anything above a Hello in a quiet network.** The window is the post-break steady state, so
  what #1-#7 measure there is the Hello cadence and the Hello size. The query/reply exchange at the
  break is *inside* the warm-up and is tested by the snapshot tables, not by a rate.
* **Summarisation, redistribution, route filters, offset lists and the stub feature.** Nothing is
  summarised or redistributed here, which is also why seven of the deviation flags are set rather
  than exercised. A second case would be needed, and it would be the one where 19.12, 19.13, 19.17,
  19.28 and 19.36 earn their keep.
* **Multiple autonomous systems.** One AS means the per-AS statistics carry index 0 and the index
  mapping - ours by address-family row position, the reference's displayed by AS number - is never
  tested. That mapping is a real risk and a two-AS case is the one that should settle it.
* **Unequal-cost load balancing and the variance multiplier.** A line has one path per prefix by
  construction.
* **The metric component specification file.** Ours is never read from disk and falls back to a
  built-in table; the reference **ends the simulation** if the file is missing or empty. A
  comparison run must not perturb it, and this case does not test what happens if it is.
* **EIGRP over anything but a point-to-point serial interface.** No broadcast segment means no
  multi-access neighbour discovery, and the Hello interval on a point-to-point serial interface is
  not the one a LAN uses.
* **Authentication, IPv6, and the reference's own `IGRP` process model.**
* **The convergence *duration*,** for the reason in section 4: neither of our two Duration series
  is ever written, and nothing is gained by comparing an empty series against a real one.

## 9. The reference side: how the scenario would be built

Not in the GUI. By program, as every shipped case's scenario is (section 13): an EMA generator
`nleigrp.em.c` beside `nlrip.em.c` under `~/netlab-oracles/opnet/ema/`, taking the base name, the
router count, the link data rate, the link delay, the 0-based break link index and the break time
on its command line, writing `NLEIGRP5.nt.m` and `NLEIGRP5.pb.m` under one base name so that
`-probe NLEIGRP5` finds the probes. Every file it writes starts with `NLEIGRP`, because the model
directory is shared and a seed list fills it.

Three properties of the installation that `nlrip.em.c` already met and this generator will meet
again:

1. **A generator's and a protocol's parameters are attributes of the *module*, not of the node
   model.** Set as node-model attribute assignments they are accepted without a word and stored
   nowhere, and the run then uses the process model's defaults with no diagnostic of any kind
   (section 18, property 3). `EIGRP Parameters` has to be declared on the module object with a
   properties object whose data type matches the process model's own definition.
2. **`-ov_file` and `-probe` are result-set names resolved against the model directory, not
   paths.** Given a path the run completes and records nothing.
3. **A result-set name can make the converter write nothing at all** - no file, no diagnostic, exit
   status 0 (section 16). The capture script must check that every export file it expected is
   non-empty before assembling a staging file.

The capture is then the two-channel procedure `rip-convergence` uses: `fetch_reference.sh` per seed
for the probe channel, `op_res_to_xml` per seed per snapshot for the table channel,
`netlab-validate parse-export` and then `parse-rtables --merge` into one `opnet.ref`. Three
snapshot durations x twenty seeds is sixty runs for the table channel plus twenty for the probe
channel; at the RIP case's measured 0.8 s of VM time per short run and a 330 s run's own cost, the
whole capture is a single batch and well inside one round trip to the VM.

The simulation attributes the run needs, all of which `ValidationCase::opnet_sim_attrs` carries and
the staging file records:

    -"IP Dynamic Routing Protocol" EIGRP
    -"EIGRP Sim Efficiency" 0
    -"IP Routing Table Export/Import" 1

## 10. What this case would add to the suite

Ten probe-channel statistics plus the table-channel numbers, so `--require-pass` rises by whatever
the final table count is - to be fixed when the case is written, not guessed here. It would be:

* the project's **second** routing-protocol comparison against the reference simulator, and the
  first one that is deterministic on both sides at the protocol layer;
* the first use of the OT routing-table channel for a protocol with a **composite** metric rather
  than a hop count, which is what makes the link rate an input rather than decoration;
* the first comparison that pins a set of *declared deviations* to the reference's behaviour and
  says which of them the operating point puts out of reach.
