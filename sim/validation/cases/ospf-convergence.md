# Case notes: `ospf-convergence`

The case itself is **data in code** (`sim/modules/validate/src/case_ospf_convergence.cpp`, which
also holds its runner and the topology table both sides are built from); this file is the long
form of its justification, which does not fit in a comment, plus the recipe for the reference
side.

## What the case is

Four routers in one OSPF area 0.0.0.0, joined by five point-to-point links, no shared segment and
no second area. Each router starts its OSPF process at a `uniform (5, 10)` s draw, brings three or
two interfaces up, forms an adjacency on each, exchanges databases and runs SPF. At **120 s** the
link between r2 and r3 fails from both ends and the network re-converges. The measurement window
is `[60.005, 240.005)` s, so it contains the whole re-convergence and none of the bring-up.

```
          l12  (10 Mbit/s, cost 10)
     r1 ------------------------------ r2
      | \                               |
      |  \  l13 (2.5 Mbit/s, cost 40)   |  l23 (6.25 Mbit/s, cost 16)   <-- fails at 120 s
      |   \                             |
      |    \-------------------------- r3
      |                                 |
      |  l41 (2 Mbit/s, cost 50)        |  l34 (5 Mbit/s, cost 20)
      |                                 |
     r4 ------------------------------- r3   (l34)
```

Runner: `ospf-convergence`, in the case's own file. Our side is built on the real `ip` module (one
`ospf`, one `ip_encap` and one `ip` module per node, wired as `sim/docs/spec-ospf.md` §17.3
describes), so the OSPF packets really travel through IP.

## Why this topology

* **Four routers, five links, one area.** Enough that a prefix is reachable two or three ways and
  that the failed link is *not* attached to the router whose traffic is compared, so the
  re-convergence at r1 is driven purely by flooding. Small enough to run 240 simulated seconds in
  under a second.
* **No shared segment, so no DR/BDR election.** That is a deliberate gap and it is listed in
  "What is NOT compared against the reference simulator" below: a broadcast segment needs an Ethernet LAN on both sides, and on our side
  the only thing that joins several `ip` modules into one segment today is a *test-only* hub
  process in the ospf module's tests, not a model. Putting the real `ethernet` module under `ip`
  would make this case a test of two modules at once and of the ARP path between them. The
  election is covered by the ospf module's own acceptance tests 14-20 against the specification;
  it is not covered against the reference simulator by this case.
* **Every link rate divides the reference bandwidth exactly.** The OSPF auto cost is
  `floor(Reference Bandwidth / interface bandwidth)` and the reference bandwidth default is
  100 Mbit/s, so rates of 10, 6.25, 5, 2 and 2.5 Mbit/s give the costs 10, 16, 20, 50 and 40 with
  no remainder at all. That removes a whole class of near-miss from the comparison: a cost that
  came out of a rounding would agree or disagree for arithmetic reasons rather than modelling
  ones. It also side-steps one real difference between the two implementations, recorded below.
* **No equal-cost tie anywhere, before or after the failure.** A tie would make the installed next
  hop depend on the tie order of the shortest-path package, which `sim/docs/ospf.md` open item 1
  says was never established on the reference side. `tests/test_case_ospf_convergence.cpp` asserts
  the absence of ties rather than trusting it: for every source, every destination router is
  reached by exactly one incident link at the minimum, and no prefix has its two attachment
  routers at equal distance.

## Every parameter, and why it has that value

| parameter | value | why, and how it corresponds |
|---|---|---|
| routers | 4 | see above. Reference side: four `ethernet4_slip8_gtwy` nodes. Ours: four nodes each running `ospf` + `ip_encap` + `ip`. |
| links | 5 point-to-point | reference: five `PPP_DS1` duplex links with the `data rate` attribute overridden per link. Ours: a stream pair between the two `ip` modules. |
| `rate_l12_bps` … `rate_l13_bps` | 1e7, 6.25e6, 5e6, 2e6, 2.5e6 | the link `data rate` on the reference side; the IP interface `speed` on ours. Both sides derive the OSPF cost from it. |
| `reference_bandwidth_bps` | 1e8 | the `Reference Bandwidth` default (100 Mbps) on both sides, left at the default deliberately. |
| `prop_delay_s` | 1e-3 | the reference link's `delay` attribute, which for a **point-to-point** link is a propagation delay in SECONDS (the `Distance Based` symbol, which we do not use, is what makes it geometric; a *bus* link's `delay` is the per-metre figure instead - that difference cost the coax case a paragraph and is worth repeating). Ours: the stream delay. 1 ms is also what gives our side a lookahead, so the case can run on 2 partitions. |
| `fail_time_s` | 120 | inside the window and far from both ends: more than one dead interval (40 s) after the window opens and 120 s before it closes, so the convergence cycle it opens is complete inside the window and cannot be clipped. Reference side: a `Failure Recovery` node whose Link Failure/Recovery Specification fails the link named `l23` at 120 s. Ours: an interface-down event posted to both ends' `ip` modules, which is what the IP observer's own link-failure event does. |
| `start_lo_s` / `start_hi_s` | 5 / 10 | the `Start Time` default of an OSPF process is literally `uniform (5.0, 10.0)` s, and our side draws from the same distribution through the same distribution-string parser. This is the case's main source of randomness and the reason it needs seeds at all. |
| `hello_interval_s` | 10 | the default. The steady-state Hello timer is `now + HelloInterval + uniform (0, HelloInterval/10)`, so the mean gap is **10.5 s**, not 10 - which is most of why the traffic numbers are random. |
| `dead_interval_s` | 40 | the default. Nothing in this case waits for it: a point-to-point link failure is reported to OSPF by IP's own interface event, not detected by a missing Hello, so the re-convergence does not contain a dead interval. That is a property of this scenario and it is why the re-convergence time is 5 s and not 45 s. |
| `retransmit_interval_s` | 5 | the default. No retransmission happens in a lossless scenario; the parameter is pinned so the two sides cannot differ if one ever did. |
| `transmit_delay_s` | 1 | the `Interface Transmission Delay` default, which ages an LSA on flooding. Left at the default on both sides. |
| `spf_delay_s` / `spf_hold_s` | 5 / 10 | the `SPF Calculation Parameters` defaults with style `LSA Driven`. The delay is what the re-convergence duration measures; the hold time is inert here (the previous calculation is tens of seconds old when the link fails) and is pinned so that it stays inert on both sides. |
| `idle_timer_s` | 5 | the `Routing Activity Idle Timer`, the simulation attribute the shared routing-convergence package reads; 5 s is its fall-back. Set explicitly on our side, left at the fall-back on the reference side. It is pinned for the *opening* of a cycle (a new disturbance must be more than one idle timer after the last one) and is **inert in the compared duration**: the timer fires at `activity + tau` and the duration is `(now - tau) - start`, so `tau` cancels identically on both sides. See the verdict section. |
| `ospf_stop_time_s` | 260 | `OSPF Sim Efficiency` is **enabled** with a 260 s stop time whenever the attribute is absent, which is the state of the reference scenario - so our side is configured the same way instead of switching efficiency off as the ospf module's unit tests do. The run ends at 240.005 s, so the stop time is never reached and the setting is inert; it is pinned so that lengthening the run cannot silently make the two sides differ. The runner refuses a duration past the stop time. |
| `mtu_bytes` | 1500 | the Ethernet MTU default. No OSPF packet in this scenario comes near it. |
| `duration_s` / `warmup_s` | 240.005 / 60.005 | the window `[60.005, 240.005)` holds exactly one convergence cycle (the failure's) and none of the bring-up: with the latest possible start at 10 s, the bring-up cycle closes within ~30 s. Both ends are offset by 5 ms off any whole second, which is step 4 of "adding a case" in `sim/docs/validation.md` - a window edge that coincides with a write instant is where a few picoseconds of the reference's own clock drift decide a whole sample. Here the Hello instants are jittered and so land nowhere in particular, which makes the offset cheap insurance rather than a necessity. |
| `seeds` | 1, 9001, … 73001 | ten widely separated seeds, the same list on both sides, so the replications are paired. Separated rather than consecutive for the reason measured on 2026-12-10 (`sim/docs/validation.md` §12). Unlike the coax case these seeds really are averaging: three of the eight numbers are random. **On our side they are independent replications; on the reference side they are NOT** - the reference's first random draw is an affine function of the seed, so an arithmetic seed list sweeps the start phase instead of sampling it. Measured in "The seeds are not replications on the reference side" below, and it is why the three traffic p-values are reported as nominal. |
| `partitions` / `threads` | 2 / 2 | the gate runs the parallel engine. `netlab-validate determinism ospf-convergence` reports **seven effective configurations** (1p/1t, 1p/2t, 2p/1t, 2p/2t, 2p/4t, 4p/4t, 4p/8t) with bit-identical numbers, so this case is also the first stochastic multi-partition protocol case. |

### Addresses

The reference simulator auto-assigns IP addresses, and a prefix is the name of a compared number,
so the two sides must agree on them. We do not reproduce the auto-addressing rule: the reference
**is** the oracle for the addresses, its own exported routing tables say what they are, and our
side carries the same literals (the table in `case_ospf_convergence.cpp`).

The map, read off the `Direct` rows of the reference's own exported tables (metric 0, keyed by the
outgoing interface). Four of the five links appear in all ten captured runs, identically; the l23
row comes from the one extra run described below, the only one in which that link still exists at
the end:

| link | routers | prefix | reference's `IFn` | lower router | upper router |
|---|---|---|---|---|---|
| l12 | r1-r2 | 192.0.0.0/24 | r1 IF4, r2 IF4 | r1 = 192.0.0.1 | r2 = 192.0.0.2 |
| l41 | r4-r1 | 192.0.1.0/24 | r1 IF5, r4 IF5 | r1 = 192.0.1.1 | r4 = 192.0.1.2 |
| l13 | r1-r3 | 192.0.2.0/24 | r1 IF6, r3 IF6 | r1 = 192.0.2.1 | r3 = 192.0.2.2 |
| l23 | r2-r3 | 192.0.3.0/24 | r2 IF5, r3 IF4 | r2 = 192.0.3.1 | r3 = 192.0.3.2 |
| l34 | r3-r4 | 192.0.4.0/24 | r3 IF5, r4 IF4 | r3 = 192.0.4.1 | r4 = 192.0.4.2 |

Two things about that table are worth stating rather than leaving as background, because getting
them wrong is what this section is for.

**The subnets are not numbered in link order.** The reference's addressing visits the links in the
order l12, l41, l13, l23, l34, which is neither the order the generator creates them in nor the
order this case tabulates them in. **Until 2026-12-10 this case's own literals were a different
map** - 192.0.1.0 for l12 through 192.0.5.0 for l13 - while the notes claimed they were the
reference's. The eight compared costs were still right, because the comparison was in fact matched
by *link* (the table two sections down carries a link column), but the stated basis for it was
false: a reader re-doing it by prefix would have found r1's 192.0.4.0 = 60 on the reference side
against 50 on ours, 192.0.4.0 being l34 there and l41 here. Our literals are now the measured ones
and `tests/test_case_ospf_convergence.cpp` pins them interface by interface against the table
above, plus every reference cost keyed by prefix. Re-running the case after the change gave
**exactly the same eight numbers**, which is the evidence that nothing compared depends on the
address literals - previously an assertion.

**The fifth subnet needed its own reference run.** l23 fails at 120 s, so its prefix is withdrawn
from every table the ten 240 s runs export: those runs cannot say what the reference called it or
which end got `.1`. One extra run at `-duration 100.005` - before the failure - exports the intact
network's tables, and that is where l23 = 192.0.3.0 with r2 = .1 and r3 = .2 comes from. It is
also a second exact cost comparison in a second topology state: see "The converged routing
tables". Staged as `rtable-intact.txt` beside the ten per-seed tables.

### Router IDs

The `Router ID` default is `Auto Assigned`, which takes IP's router id - derived from the first
loopback or the first interface address. Our side sets the router id explicitly to the first
interface's address, which is the same rule applied by hand. **Nothing this case compares depends
on the value**: there is no DR election (no shared segment), no equal-cost tie to break and no
area boundary, and the router id does not enter a packet size, a cost or a timer. It does appear
in the LSA Link State IDs, which the case counts but does not read.

## What is compared, and what each number tests

| statistic | reduction | what it is | reference-side name |
|---|---|---|---|
| `r1.ospf` `OSPF.Traffic Sent (bits/sec)` | sum | the total size of every OSPF packet r1 sent in the window | `...r1.ospf.OSPF.Traffic Sent (bits/sec)` |
| `r1.ospf` `OSPF.Traffic Sent (bits/sec)` | count | the same series counted: exactly two samples per packet | the same |
| `r1.ospf` `OSPF.Traffic Received (bits/sec)` | sum | the total size of every OSPF packet r1 received | `...r1.ospf.OSPF.Traffic Received (bits/sec)` |
| `r2.ospf` `OSPF.Router Convergence Duration` | mean | the re-convergence cycle at an endpoint of the failed link | `...r2.ospf.OSPF.Router Convergence Duration` |
| `r1.ospf` `OSPF.Router Convergence Duration` | mean | the same cycle two hops away | `...r1.ospf.OSPF.Router Convergence Duration` |
| `harness` `OSPF.Router-LSAs in the area 0 database` | last | 4, read out of r1's database | derived, **analytic only** - see "not compared" below |
| `harness` `OSPF.Network routes after re-convergence` | last | 4, the surviving link prefixes of the OSPF table | derived, **analytic only** - see "not compared" below |
| `harness` `OSPF.Sum of route costs after re-convergence` | last | 160 | derived, **analytic only** - see "not compared" below |

The per-prefix OSPF **costs**, which are the numbers that must agree exactly, *are* compared
against the reference simulator - eighteen of them, out of its own exported routing tables: the
eight OSPF-learned rows of the converged network and the ten of the intact one. They
are not statistics and cannot enter `opnet.ref`, so they are tabulated below with their provenance
instead of carrying a verdict from the harness.

**Why both a sum and a count of one series.** Both models write every rate statistic as a value
followed by `0.0` at the same instant, so the sum of the values is a number of bits and the number
of samples is twice the number of packets. Comparing both separates a wrong *packet size* from a
wrong *packet count*; a bits-only comparison cannot tell them apart, and the Hello packet size -
384 bits here, the one-neighbour form - is exactly the kind of fact worth pinning. The two are
**not** two independent agreements, though: in this window they are an exact affine function of
each other, which the verdict section works out. (The Hello's empty form is 352 bits and its
neighbour entry 32, but neither is observable in this window - see "What is NOT compared".)

**Why the convergence duration is the interesting timer.** The reference model does not measure
convergence itself: it registers with a routing-convergence package shared by all its routing
protocols, and signals one event per LSA installation. A cycle opens at the first event after a
quiet period and closes one `Routing Activity Idle Timer` (5 s) after the **activity time** of the
last event - and OSPF passes the routing table's *next scheduled SPF time* as that activity time,
not "now". So the duration is "from the first LSA installation of this disturbance to the SPF run
that settles it". Our side did not have this statistic; it was implemented for this case
(`sim/modules/ospf/src/convergence.cpp`, tests in `tests/test_convergence_stat.cpp`) and the
reference model's own OSPF example annotation agrees with what it produces: "the convergence
duration is 5 seconds, as most of it is the SPF calculation delay".

## The numbers, and where they come from

### Analytic (closed form)

`sim/validation/reference/ospf-convergence/analytic.ref`, five of the eight numbers:

| statistic | value | derivation |
|---|---|---|
| router-LSAs | 4 | one per router; a point-to-point network has no network-LSA, there is one area and no ABR or ASBR. |
| network routes after the failure | 4 | the five link prefixes less the failed link's. |
| sum of r1's route costs | 160 | 10 (l12) + 40 (l13) + 50 (l41) + 60 (l34). |
| re-convergence at r2 | 5 s | the SPF delay; see above. |
| re-convergence at r1 | 5 s | the same cycle; the two differ in when they start, not in how long they last - so these two rows are one number, not two. |

The three control-traffic numbers have **no** closed form and the case says so
(`StatTarget::no_closed_form`): the window holds 17 or 18 Hellos per interface depending on the
phase the random process start and the accumulated jitter happen to produce, so the sum is a
random variable whose expectation is an approximation. Writing that approximation into the
reference file would hand the comparison a band that cannot be justified.

Per-router converged costs, the whole table, recomputed by the case's own Dijkstra and checked
against a hand-written table in `tests/test_case_ospf_convergence.cpp`:

| from | l12 | l23 | l34 | l41 | l13 |
|---|---|---|---|---|---|
| r1 intact | 10 | 26 | 46 | 50 | 40 |
| r2 intact | 10 | 16 | 36 | 60 | 50 |
| r3 intact | 26 | 16 | 20 | 70 | 40 |
| r4 intact | 46 | 36 | 20 | 50 | 60 |
| r1 after | 10 | - | 60 | 50 | 40 |
| r2 after | 10 | - | 70 | 60 | 50 |
| r3 after | 50 | - | 20 | 70 | 40 |
| r4 after | 60 | - | 20 | 50 | 60 |

### Ours

`netlab-validate run ospf-convergence`, ten seeds, window `[60.005, 240.005)` s:

| statistic | mean | sd | spread |
|---|---|---|---|
| bits sent by r1 | 23296 | 271.5 (1.17 %) | 23104 … 23872 |
| sample writes by r1 | 115 | 1.41 | 114 … 118 |
| bits received by r1 | 23232 | 313.5 (1.35 %) | 22848 … 23616 |
| re-convergence at r1 and at r2 | 5.000000 | 0 | the same value in all ten runs: exactly 5 at r2, 5 + 1.4e-14 at r1 (one double rounding of 125.001 - 0.001 - 120) |
| router-LSAs / routes / cost sum | 4 / 4 / 160 | 0 | exact in all ten runs |

### Theirs, and the verdict

Ten runs of `NLOSPF-conv4`, the same ten seeds, reduced over the same window with the same
arithmetic (`sim/validation/reference/ospf-convergence/opnet.ref`; §14 of
`sim/docs/validation.md` carries the write-up). `netlab-validate run ospf-convergence`:

| statistic | reduction | reference | ours | difference | band | verdict |
|---|---|---|---|---|---|---|
| `r1.ospf` `OSPF.Traffic Sent (bits/sec)` | sum | 23488 ± 362.0 | 23296 ± 271.5 | -192, -0.82 % | 4 % = 939.5 | pass |
| `r1.ospf` `OSPF.Traffic Sent (bits/sec)` | count | 116 ± 1.886 | 115 ± 1.414 | -1, -0.86 % | 4 % = 4.64 | pass |
| `r1.ospf` `OSPF.Traffic Received (bits/sec)` | sum | 23001.6 ± 198.3 | 23232 ± 313.5 | +230.4, +1.00 % | 4 % = 920.1 | pass |
| `r2.ospf` `OSPF.Router Convergence Duration` | mean | 5 s, sd 0 | 5 s, sd 0 | 0, bit-identical | 1 ms | pass |
| `r1.ospf` `OSPF.Router Convergence Duration` | mean | 5 s, sd 0 | 5 s, sd 0 | 2.8e-13 relative | 1 ms | pass |

`8 pass, 0 fail, 0 inconclusive, 0 without reference, 0 error`; five against the reference
simulator and three against the closed form.

**How many independent quantities those five rows really are: three.** The verdict line counts
comparisons, not degrees of freedom, and for this scenario the two differ:

* **`sent|sum` and `sent|count` are exactly collinear.** Both samples contain the same six
  non-Hello packets in the window, so `sum = 3520 + 384 H` and `count = 12 + 2 H` for the same
  Hello count `H`, i.e. `sum = 23104 + 192 (count - 114)` exactly. Every observed pair on both
  sides obeys it (23104/114, 23488/116, 23872/118), and the harness prints the *same* difference
  p = 0.197682 for the two rows, which is the collinearity showing through. They are still worth
  comparing both ways - a wrong packet *size* moves one and not the other, which is the whole
  point of the pair - but they are one measurement with two readings, not two agreements.
* **The two convergence durations are one constant, and it is the SPF delay this case configured.**
  `convergence_close()` (`sim/modules/ospf/src/convergence.cpp`) writes
  `duration = (now - tau) - start` with the timer armed at `activity + tau`, so `tau` cancels
  identically and the duration is `activity - start` = the next scheduled SPF time less the first
  installation = **the 5 s SPF delay**, whatever the `Routing Activity Idle Timer` is. The
  reference's samples (125.00000 s at r2, 125.00112 s at r1, both of value 5) have the same
  structure. So r1's and r2's rows are the same number twice, the agreement is "both models
  resolve this cycle to exactly one SPF delay", and the quantity is one the case itself set. It is
  a real statement - a model that scheduled a second SPF run, applied the hold time, or waited a
  dead interval would not produce it, and ours agrees to 2.8e-13 relative - but it is not an
  independent third and fourth measurement, and the same statistic has an **open disagreement
  (O-V2)** in the bring-up regime of the very same runs.

So the honest count is: **two independent random quantities** (how many jittered Hellos r1 sends
in the window, and how many it receives - the sent and received 384-bit counts move
independently, 515 against 520 on our side and 520 against 514 on the reference's) and **one
deterministic constant** against the reference simulator, plus three structural integers against
the closed form, plus **eighteen exact per-prefix costs** out of the reference's own exported
tables (eight after the failure, ten intact) which carry no harness verdict. The strength of this
case is in the per-sample histogram below and in those eighteen costs, not in the number eight.

**The three traffic p-values are nominal, not confidence.** `netlab-validate` prints TOST
p = 3.65e-5, 7.36e-5 and 1.43e-5 and difference p = 0.198, 0.198 and 0.068; the verdict rule takes
the equivalence branch on them. Both tests assume the two samples are independent replications,
and on the reference side they are not (next section). What the data does support is stated
there: the direction and the size of the differences, the band they sit in, and a sensitivity
check.

The two convergence durations have zero variance on both sides, so they take the **exact** branch
of §2's verdict rule and no t-test is involved at all - which makes them the one pair in the table
whose verdict is unaffected by the sampling problem, and also, per the paragraph above, the pair
that carries the least new information.

**The bands were declared before the capture** and are untouched by it: 4 % relative on the two
traffic sums and the count, sized as about three standard deviations of our own measured spread
(1.17 % and 1.35 % of the mean), and 1 ms absolute on the durations, sized as the bound the
missing transmission delay puts on a cycle boundary (two shifts of 0.45 ms). The measured
differences sit 4.9x, 4.6x and 4.0x inside the traffic bands and exactly 0 inside the timing one.

### The seeds are not replications on the reference side

MEASURED 2026-12-10, after the capture, on the staged series themselves. r1's first write instant
*is* its `uniform (5, 10)` s process-start draw, so the ten staged series expose the reference's
first random draw directly. In the case's seed order:

| seed | 1 | 9001 | 17001 | 25001 | 33001 | 41001 | 49001 | 57001 | 65001 | 73001 |
|---|---|---|---|---|---|---|---|---|---|---|
| reference's draw (s) | 8.9714 | 6.1751 | 6.4970 | 6.7390 | 7.0502 | 7.3164 | 7.6125 | 7.8895 | 8.2180 | 8.4927 |
| ours (s) | 7.2463 | 9.8712 | 6.2112 | 7.1175 | 8.7742 | 9.3679 | 8.4347 | 5.9635 | 9.8461 | 5.4947 |

Over the nine seeds 9001…73001 the reference's draw **rises monotonically** and is affine in the
seed: a least-squares fit gives `draw = 5.8548 + 3.6034e-05 · seed` with R² = **0.99952** and no
residual larger than 30 ms. One full sweep of the 5 s support therefore takes about **138,800**
seed units, and this list, spaced 8000 apart, covers 2.796 s of it - 56 %, with a sample spread of
0.907 s against the distribution's own 1.443 s. A specified 9-long increasing run has probability
1/9! = 2.8e-6 under independence. (Seed 1 is off that line by 3.12 s modulo 5, so the relation is
affine over the measured range rather than globally; the line is what matters here.) Our own side,
by contrast, behaves like replications: longest increasing run 4 of 10, correlation with the seed
-0.139, span 4.38 s of 5.

What follows, and what does not:

* **The p-values have no valid interpretation** and are reported as nominal. The direction is
  known: the sweep *understates* the phase spread by a third, hence understates the reference's
  standard error, hence makes TOST too eager rather than too cautious.
* **The pass survives a correction for it.** Scaling the reference's standard deviation by
  1.443/0.907 - the ratio of the true phase spread to the swept one, which is the crudest
  defensible correction - moves the three TOST p-values to 1.3e-3, 2.1e-3 and 5.7e-5, still far
  below α = 0.05. This is a sensitivity check, not a confidence statement.
* **The restricted range does not explain the measured differences.** The reference's mean draw is
  7.4962 s against the distribution's 7.5, and the compared count rises 1.613 writes per second of
  phase, so the induced bias is 0.006 writes - 1.2 bits on a sum where the measured difference is
  -192. Our own mean draw sits 0.34 s *higher* than theirs and our count comes out *lower*, so the
  -0.82 % is not a phase-range artefact either.
* **No arithmetic seed list fixes this.** Because the map is affine in the seed, any list in
  arithmetic progression is a lattice sweep of the start phase; a wider spacing sweeps more of the
  support but is no more independent. Re-picking the seeds after seeing the results is also exactly
  what this project's rules forbid. So the seeds stay, the claim is narrowed, and the general
  lesson is recorded in `sim/docs/validation.md` §12 beside the coax-case measurement it
  contradicts (that case has no random process start, so "no seed-stream dependence is detectable"
  never transferred to this one).
* **The harness now notices by itself.** `build_reference` runs `seed_order_check` over the first
  write instant of every exported series, in seed order, and records a `seed-order-warning` in the
  reference file's own provenance when that sequence follows the seed list - which this capture's
  does, for two of its four patterns (Spearman +0.455, monotone run 9 of 10, p ≤ 1.1e-5), so the
  two lines are in `opnet.ref` and `parse-export` prints them. Nothing in the reduced numbers shows
  this, which is why the check looks at the instants; and it needs *both* of its criteria, because
  the one seed off the affine line drags the rank correlation under the Spearman threshold on its
  own. Tested on exactly this data in `tests/test_opnet_export.cpp`, against our own draws for the
  same seeds, which it does not flag.

The two convergence durations and the eighteen per-prefix costs are unaffected: they are
deterministic in every run on both sides, so how the seeds are spaced cannot change them.

### The cycle's absolute instants, which the compared duration cannot see

The duration is a *difference*, so everything common to both ends of the cycle cancels out of it.
The instants themselves do not cancel, and they are worth putting side by side because they are
where the one parameter that cannot correspond - the reference serialises a packet onto the link
and our streams do not - becomes a number instead of a bound. Both sides are seed-independent here,
in all ten runs:

| instant | reference | ours | difference |
|---|---|---|---|
| the failure | 120.000000 | 120.000000 | 0 |
| r2's cycle closes (adjacent to the failure) | 125.000000 | 125.000000 | **0, exactly** |
| the first flooded LS Update reaches r1 | 120.0011224 | 120.0010000 | +122.4 µs |
| r1's cycle closes (two hops away) | 125.0011224 | 125.0010000 | +122.4 µs |

So **r2's cycle is exact on both sides** - it opens at r2's own interface event and closes one SPF
delay later, so no propagation and no serialisation enters either end of it - and **r1's whole
cycle is shifted by 122.4 µs**, which is the
serialisation of the frame that carries the first flooded update on l12 (122.4 µs is 1224 bits at
that link's 10 Mbit/s; the breakdown of the 608-bit OSPF packet plus the reference's IP and
link-layer overhead into those 1224 bits has not been measured). The shift lands on the cycle's
opening *and* its closing instant, because the close is the opening plus the SPF delay on both
sides, so it **cancels exactly in the duration** - which is why the two durations agree to 2.8e-13
relative rather than differing by 0.1 ms.

That makes the 1 ms band on the durations conservative by construction rather than by luck: the
mechanism it was sized for cannot move the compared quantity at all in this scenario, and the
measurement above is what says so. It also means the band is *not* being exercised, so it is not
evidence that the two convergence rules agree to a millisecond - only that they agree in this
regime, where the whole cycle is one disturbance and one SPF run.

### The packet series, compared sample by sample

A reduction cannot see a statistic's *shape*, which is the lesson issue E-V5 left behind
(`sim/docs/ethernet.md`): the coax case's `Load` agreed under four reductions and disagreed 100 %
under a fifth. So r1's two traffic series were also compared as series - every non-zero write in
the window, over all ten seeds, bucketed by size:

| packet size | sent, reference | sent, ours | received, reference | received, ours |
|---|---|---|---|---|
| 352 bits | 20 | **20** | 30 | **30** |
| 384 bits | 520 | 515 | 514 | 520 |
| 608 bits | 20 | **20** | 10 | **10** |
| 800 bits | 20 | **20** | 20 | **20** |
| total packets | 580 | 575 | 574 | 580 |

The two sides use **the same four packet sizes and no others**, and every count except the
384-bit one is identical - 20 sent and 10 received LS Updates of 608 bits, 20 of 800 bits each
way, 20 sent and 30 received 352-bit packets, over ten runs.

**What each size is, classified rather than assumed.** 352 bits = 44 bytes is ambiguous: it is
both a 24-byte OSPF header plus a 20-byte LSA header (one LS Acknowledgement) and a 24-byte header
plus a 20-byte Hello body (a Hello that lists no neighbour). In *this window* it is always the
acknowledgement, and both sides' own per-message-type series say so:

* ours, seed 1: `OSPF Process.Hello Traffic Sent (bits/sec)` holds 51 writes in the window and
  **all 51 are 384 bits**; the two 352-bit writes are in
  `OSPF Process.Link State Acknowledgement (Multicast) Traffic Sent (bits/sec)`, at
  t = 122.96168 and 123.19727 s. Over all ten seeds: 515 Hello writes, every one 384 bits, and all
  20 of the 352-bit writes are multicast acknowledgements.
* the reference, every seed: its 352-bit writes fall at 122.5…123.5 s, right after the 120.001 s
  flood, and never at the ~10.5 s Hello cadence (seed 1: 122.517 and 123.060 s sent; seed 9001:
  122.737 and 123.461 s) - 2 sent and 3 received per run, exactly as on ours.

That is also what the scenario requires: the window opens at 60.005 s, by which time every
adjacency is Full, so a Hello with an empty neighbour list cannot occur in it on either side.

So **the 352-bit column pins the LS Acknowledgement's geometry and the delayed-acknowledgement
count** (2 sent, 3 received per run, identical on both sides), not the Hello's empty form. The
384-bit column pins the Hello carrying one neighbour. **The 32-bit neighbour-list entry is NOT
pinned by this comparison**: it would take a 352-bit Hello beside a 384-bit one, and the only
empty Hellos in these runs are in the bring-up, which this window deliberately excludes. (An
earlier version of this paragraph claimed the pair 352/384 pinned it; it does not.) 608 and 800
bits are the LS Updates of the re-convergence, and their counts being equal to the unit says the
flooding carries the same number of LSA bodies in the same number of packets on both sides.

The only column that differs is the 384-bit Hello, by 5 packets in 520 one way and 6 in 520 the
other - and that is the random quantity the case's seeds exist to average: a steady-state Hello
goes out at `now + 10 + uniform (0, 1)` s, so the number of Hellos a 180 s window holds is 17 or
18 per interface depending on phase. Our mean gap and theirs are the same; which side gets the
extra Hello is the draw.

**The histogram reproduces the compared sums exactly**, which is what makes this more than a
side-check: `20·352 + 520·384 + 20·608 + 20·800 = 234880`, over ten seeds, is the reference's
compared mean of 23488 to the last digit, and `20·352 + 515·384 + 20·608 + 20·800 = 232960` is
our 23296; `30·352 + 514·384 + 10·608 + 20·800 = 230016` is their 23001.6 and
`30·352 + 520·384 + 10·608 + 20·800 = 232320` is our 23232. Twice the packet count is the write
count, 116 and 115. So the sent comparisons have exactly **one** degree of freedom between the two
simulators - how many jittered Hellos the window holds - and the received comparison one more, and
every other term is identical. The -0.82 % is not a packet-size error, a missing acknowledgement or
a double-counted update; the arithmetic rules all three out rather than an argument doing it.

### The converged routing tables, read off the reference side

The reference's own `IP Routing Table Export/Import` = 1 writes every router's converged common
route table into the run's OT report. Measured over the ten seeds, the whole network's **routes,
protocols, metrics, outgoing interfaces and next hops are identical in all ten runs**
(`rtable-seed-*.txt` in the staging directory). The **insertion times are not**, and the earlier
"the whole network's table is identical in all ten runs" was wrong about that: the bring-up
insertions follow the random process start, e.g. r2's 192.0.1.0/24 and 192.0.2.0/24 are inserted
at 31.336 s for seed 1, 24.350 s for seed 9001 and 22.029 s for seed 17001, and r3's 192.0.1.0/24
at 30.642 / 31.948 / 23.108 s. Only the **post-failure** insertions are seed-independent, which is
the part quoted two paragraphs down. These are the OSPF-learned entries after the failure:

| router | prefix | link | reference metric | ours (analytic, this file's cost table) |
|---|---|---|---|---|
| r1 | 192.0.4.0/24 | l34 | 60 | 60 |
| r2 | 192.0.1.0/24 | l41 | 60 | 60 |
| r2 | 192.0.2.0/24 | l13 | 50 | 50 |
| r2 | 192.0.4.0/24 | l34 | 70 | 70 |
| r3 | 192.0.0.0/24 | l12 | 50 | 50 |
| r3 | 192.0.1.0/24 | l41 | 70 | 70 |
| r4 | 192.0.0.0/24 | l12 | 60 | 60 |
| r4 | 192.0.2.0/24 | l13 | 60 | 60 |

**Eight of eight agree exactly**, which is the comparison that must be exact, the cost being a
deterministic function of the reference bandwidth and the link rates and nothing else. The prefix
of the failed link, 192.0.3.0/24, is **absent from every router's table in every run**, so the
withdrawal is measured and not assumed. The prefix-to-link map is the reference's own
auto-assignment, read out of the same export and tabulated under "Addresses" above.

And the same table **before** the failure, from the extra `-duration 100.005` run (seed 1). Ten
more OSPF-learned rows, in a second topology state, and the only export in which the failed link's
own prefix appears at all:

| router | prefix | link | reference metric | ours (analytic) |
|---|---|---|---|---|
| r1 | 192.0.3.0/24 | l23 | 26 | 26 |
| r1 | 192.0.4.0/24 | l34 | 46 | 46 |
| r2 | 192.0.1.0/24 | l41 | 60 | 60 |
| r2 | 192.0.2.0/24 | l13 | 50 | 50 |
| r2 | 192.0.4.0/24 | l34 | 36 | 36 |
| r3 | 192.0.0.0/24 | l12 | 26 | 26 |
| r3 | 192.0.1.0/24 | l41 | 70 | 70 |
| r4 | 192.0.0.0/24 | l12 | 46 | 46 |
| r4 | 192.0.2.0/24 | l13 | 60 | 60 |
| r4 | 192.0.3.0/24 | l23 | 36 | 36 |

**Ten of ten agree exactly**, so the whole intact cost table of this file is now measured against
the reference and not only recomputed - eighteen exact per-prefix agreements in total, over two
topology states. Both tables are pinned, keyed by prefix, in
`tests/test_case_ospf_convergence.cpp`.

Two further facts come out of the same export and are recorded because they are measurements, not
because anything compares them: the insertion time of a reinstalled route is **120.000 s** at a
router attached to the failed link (r2's and r3's changed routes) and **125.001 s** two hops away
(r1's and r4's), i.e. the adjacent routers reinstall at the interface event and the distant ones
after the 5 s SPF delay; and no table has a default route (every one of them reports its gateway
of last resort as unset), so nothing of the kind is interfering with the count.

**What this export is NOT.** It is the IP *forwarding* table after administrative-distance
resolution, so a router's own interface prefixes appear in it as `Direct` with metric 0 and carry
no OSPF cost at all - r1 has three such entries and exactly one OSPF route. The two derived
numbers this case counts (`Network routes after re-convergence` = 4 and
`Sum of route costs after re-convergence` = 160) are read on our side out of the **OSPF protocol's
own routing table**, which holds an entry for every network in the area including the router's own
stub networks, at the SPF cost. Those are two different tables and the numbers are not comparable;
they stay analytic-only and are listed under "What is NOT compared against the reference
simulator". Nothing was adjusted to make
them line up: 160 is still what our Dijkstra and our model both say, and the reference's agreement
on the eighteen remote costs is the part of it that can be checked against the reference at all.

## The reference side: how the scenario is built

Not in the GUI. `nlospf.em.c`, outside this repository with the reference tooling in
`~/netlab-oracles/opnet/ema/`, writes `NLOSPF-conv4.nt.m` (the network) and `NLOSPF-conv4.pb.m`
(the probe list) straight into the simulator's model directory:

These are the commands the assembler actually issues, copied out of `nlospf_capture.sh` and the
staging headers rather than written from memory - the version this file carried until 2026-12-10
quoted `-duration 240`, no `-kernel_type`, and omitted the second simulation attribute, which is
the one the whole per-prefix-cost comparison depends on:

```
NLOSPF.dev32.i0.em.x NLOSPF-conv4 1e7 6.25e6 5e6 2e6 2.5e6 l23 120 1e-3
op_runsim -net_name "NLOSPF-conv4" -duration 240.005 -seed <s> -kernel_type optimized \
          -ov_file "<rset>_s<s>" -log_file "<rset>_s<s>" -noprompt -probe "NLOSPF-conv4" \
          -"IP Dynamic Routing Protocol" OSPF -"IP Routing Table Export/Import" 1
```

`-duration` is **240.005** and not 240: the window closes at 240.005 s, and a run 5 ms short would
leave the end of it empty with nothing in the numbers to say so - every sample that should be
there is simply absent. That hole is now closed on the harness side as well: `nl_stage_header`
records the run's `-duration` as `#@duration`, and `parse-export` / `capture-reference` refuse a
staging file whose declared duration is not the case's own, one that ends before the window
closes, and a set of runs of differing lengths (`check_export_run_duration`, pinned by
`tests/test_opnet_export.cpp`). The ten seeds were re-captured on 2026-12-10 so that this
reference's own staging files carry the field; every staged number came out byte for byte
identical, so `opnet.ref` changed only in its provenance lines.

What it builds, and the four things that had to be measured to build it:

1. **OSPF is not on by default.** The per-interface `Routing Protocol(s)` default of a router
   interface is **RIP**, so a scenario that does nothing gets RIP and no OSPF at all. The
   simulation attribute **`IP Dynamic Routing Protocol`**, when it is not `Default`, overrides
   every interface's setting, and it can be given on the batch runner's own command line -
   MEASURED: the same scenario runs 758 events without it and 5003 with
   `-"IP Dynamic Routing Protocol" OSPF`. That is the whole OSPF configuration: everything else
   is left at the model's defaults on purpose, and our side is set to the same defaults one by
   one.
2. **A point-to-point link's `delay` is seconds.** The pipeline computes the propagation delay
   from the link's `delay` attribute directly, and only falls back to geometry when the attribute
   carries the `Distance Based` symbol. A bus link's `delay` is a per-metre figure instead, which
   is the form the coax case needed; confusing the two would silently scale every delay by the
   link's length.
3. **The link failure is a node, and its two attributes have to be written the way the node model
   promotes them.** A `Failure Recovery` utility node with a one-row
   `Link Failure/Recovery Specification` (`Name` = the link object's name as a string,
   `Time` = seconds, `Status` = Fail) fails exactly one duplex link at exactly one time.

   The first version of the generator wrote that table and the link **never failed**, which is the
   trap `sim/docs/validation.md` §13 names ("the simulator silently discards a value for a
   promoted attribute it cannot match, which is a trap worth naming because the scenario then runs
   and produces plausible, wrong numbers"). MEASURED 2026-12-10 in the run's own statistics, which
   are the witness that settles it: with the first form, r1's `Traffic Sent` series holds nothing
   but 384-bit Hellos across t = 120 s and its `Router Convergence Duration` holds a single
   sample - the bring-up cycle at t = 33.97 s - and none at all afterwards, in a 240 s run whose
   specification says the link fails at 120 s. With the corrected form, the same scenario and the
   same seed send two 608-bit and two 800-bit packets at t = 120.0011 s and both compared routers
   report a cycle that closes at t = 125 s. Two mistakes, in one attribute-setting call (the
   generator API's own names for all of this are in `~/netlab-oracles/opnet/ema/README.md`, where
   the call-level recipe belongs; `sim/CONTRACT.md` keeps them out of this repository):

   * `Failure/Recovery Modeling` was declared as a toggle **with** a symbol map and set by
     *contents*. The installed node model promotes it from the failure node's own
     `Failure/Recovery Modeling`, whose declared default is already `Enabled` (read from the
     process model's attribute declaration in the installation, which is also where `Status`'s two
     symbols `Fail`/`Recover` and the row's field names come from). So the right thing is not to
     set it at all, and the generator no longer does.
   * `Status` was also set by contents against a symbol-mapped declaration. It is a **plain
     toggle** - data type 2, no symbol map - and is set as a toggle, whose "off" value is `Fail`.

   Which of the two was decisive was not isolated, and the mechanism below is therefore a
   **hypothesis and not a measurement**: the attribute-setting call takes a varargs list, so a
   pair the simulator cannot match *may* take the rest of the list - here the specification table
   itself - with it. What is measured is only that both forms were wrong against what the
   installation promotes and that the corrected scenario fails the link. Isolating it costs a
   controlled VM round trip on a shared machine and would change nothing, since each promoted
   attribute is now set in its own call either way, so that one bad pair can only cost its own
   attribute.

   **What is NOT evidence here**, recorded because it misled this case once: reading the written
   model back through the generator and looking for the attribute in the generated code. Two
   reasons, and the second is the stronger one. The generated program is ~250k lines and a
   promoted attribute's assignment sits far from its object's own attribute block, so "it is not
   in the object's block" says nothing; and the read-back goes through the same API, with the same
   model shortage, as the write (next paragraph), so it is not an independent check of anything.
   The run's own statistics are the witness.

   **The model write reports missing model files, and for this scenario that is benign.** MEASURED
   2026-12-10 by regenerating the whole scenario from the same source under a throwaway name: the
   write step reports a recoverable port-assignment error and then that model files are missing,
   warning that the written network will therefore lack attribute data, and it names all ten
   objects - `ethernet4_slip8_gtwy` for the four routers, `Failure Recovery` for the failure node,
   `PPP_DS1` for the five links. The cause is the
   installation's model-directory preference, which names the user model directory only, so the
   generator cannot resolve the shipped models it refers to; the simulator itself resolves them
   when it builds the network. It is a warning and this case does not rely on reading it: the
   regenerated scenario, run at seed 1, reproduced **all four staged series byte for byte**, which
   is what settles it. (The same report on another case's scenario was measured the same way and
   has the same cause.)
4. **The routing tables come out of the IP module's own OT report.** The simulation attribute
   `IP Routing Table Export/Import` set to **1** makes every router write its IP common route
   table - one row per route, carrying the destination with its prefix length, the **metric**,
   the protocol that put it there, the outgoing interface, the next hop and the insertion time -
   into the run's `.ot` report file, which `op_res_to_xml` converts to text. 1 is
   the attribute's **export** value in the installed model's own header (0 = not used,
   2 = import), and the OSPF process reads the same attribute. That channel is used in place of an `IP Attribute
   Config` node with `IP Route Table Export`: it needs no second utility node, no second promoted
   compound attribute and no file in the model directory to clean up, and it is the channel the
   `rip-convergence` case established. It is not a statistic and cannot go into `opnet.ref`, so
   the measured table is quoted below with its provenance instead.

The probe list carries one probe per compared statistic, every one with `capture mode "normal"` so
that the raw sample series is recorded rather than a bucket grid, plus the two global OSPF
statistics for cross-checking.

## Parameters that could not be made to correspond, and what that costs

1. **Transmission delay.** The reference's point-to-point links serialise a packet
   (`size / data rate`); our streams do not. The largest OSPF packet this scenario sends is an LS
   Update carrying four LSA bodies, under 900 bits, which on the slowest link (2 Mbit/s) takes
   **0.45 ms**. It can shift the instant at which a convergence cycle opens or closes by at most
   that, twice, so it bounds the difference in the re-convergence duration at 0.9 ms - which is
   the equivalence band this case declares for that number (1e-3 s), and 1/5000 of the quantity.
   It cannot move a compared *sum* at all, because a sum does not care when a packet was sent.
   **Now measured rather than bounded**: the shift is 122.4 µs, seed-independent, visible in the
   absolute instants of r1's convergence cycle and in the arrival of the first flooded update, and
   it cancels exactly in the compared duration because it moves both ends of the cycle together.
   See "The cycle's absolute instants" above.
2. **The interface bandwidth's unit.** The reference reads the connected link's `data rate` in
   bit/s and then stores it as a whole number of **kbit/s** before OSPF divides the reference
   bandwidth by it; we keep bit/s. For a rate that is a whole number of kbit/s - which all five
   of this case's rates are - the two are identical. A rate of, say, 1 544 400 bit/s would give
   the reference `floor(1e8 / 1544000) = 64` and us `floor(1e8 / 1544400) = 64` as well here, but
   the truncation is real and a case with an odd rate could expose it. It is listed as an open
   item in `sim/docs/ospf.md` rather than hidden in this case.
3. **DR/BDR election** is absent from the topology, as explained above.
4. **The network-level convergence statistic** (`OSPF.Network Convergence Duration (sec)`) is
   deliberately not implemented on our side: it is a single object shared by every router in the
   network, i.e. mutable state touched from every partition, which `sim/CONTRACT.md`'s determinism
   rule does not allow us to copy directly - the same reason the LSA sequence counter is per
   router here. The per-router pair carries the same information for this case and is compared
   instead; the reference scenario's probe list collects the global one as well, so it can be
   exported whenever it is wanted, but the capture of 2026-12-10 converted only the four compared
   patterns and the staging text therefore does not hold it.

## What is NOT compared against the reference simulator, and why

Every one of these is a quantity this case could be read as covering and does not. Each is left
out because comparing it would mean comparing two different things, not because it disagreed.

1. **The number of router-LSAs in the database** (our derived number, 4). The reference's
   link-state database does come out as text, but through a different channel from the routing
   table: a per-router promoted compound attribute `OSPF Link State Database` with a `Status`
   toggle and an export-time list, read by the OSPF process through the OMS OT-table package.
   That is a third promoted compound attribute to get exactly right on four nodes, after one of
   them had already cost this case a whole run, and it was judged not worth a further VM round
   trip on a machine several agents are sharing. The number stays checked against the closed form
   (one router-LSA per router; a point-to-point network has no network-LSA and there is one area
   with no ABR or ASBR), and the channel is named here so that the next case can open it.
2. **The route count and the sum of the route costs** (our derived numbers, 4 and 160). Ours are
   read out of the OSPF protocol's own routing table, which carries every network of the area
   including the router's own stub networks at the SPF cost. The reference exports its IP
   *forwarding* table, in which a directly connected prefix is a `Direct` route of metric 0 and
   no OSPF cost survives for it - r1 has three of those and one OSPF route. Comparing 4 against
   "1 OSPF route plus 3 Direct", or 160 against 60, would be comparing two different tables. What
   *is* comparable out of that export is every per-prefix OSPF cost, and all eighteen agree
   exactly (above). Making the two numbers comparable needs a reference-side export of the OSPF routing
   table rather than the IP one - the same `OSPF Link State Database`-style channel as item 1.
3. **DR/BDR election**, because the topology has no shared segment (see "Why this topology").
4. **The bring-up convergence cycle.** It is outside the window on purpose, and the two sides
   disagree about it: the reference writes 25 s in nineteen of twenty (router, seed) pairs and
   15 s in the twentieth, closing the cycle anywhere in 24.35 .. 34.71 s, while ours writes a
   continuous 20.13 .. 24.91 s and always closes the cycle at exactly t = 30.000000 s. Quantified
   as issue **O-V2** in `sim/docs/ospf.md`. The
   re-convergence cycle, which is what this case compares, agrees exactly at 5.000 s on both
   sides in all ten seeds at both routers.
5. **The insertion times of the reinstalled routes** (120.000 s adjacent to the failure,
   125.001 s two hops away on the reference side). Our model exposes no equivalent statistic, so
   there is nothing of ours to put beside them; they are recorded above as a measurement of the
   reference's behaviour, not as a comparison.
6. **Adjacency state timing per se** - the instant each neighbour reaches Full. Neither side
   publishes it as a statistic: the reference's OSPF module registers traffic, convergence and
   LSA-rate statistics, not a per-neighbour state timestamp. What the case compares instead is
   what a Full adjacency *produces* and what is observable on both sides: the Hello exchange
   (384-bit Hellos, whose counts match except for the jitter phase), the acknowledgements it
   provokes (352-bit, which match packet for packet), the database exchange and the SPF result
   (the costs, which agree exactly), and the re-convergence cycle. The adjacency state machine
   itself is covered against the specification by the ospf module's own acceptance tests.
7. **The Hello packet's empty form, and therefore the size of a neighbour-list entry.** Every
   Hello in the window carries exactly one neighbour on both sides, so the window holds only the
   384-bit form; the 352-bit packets in it are acknowledgements, not empty Hellos (see "The packet
   series"). An empty Hello happens only during the bring-up, which the window excludes on
   purpose, and the two sides disagree about the bring-up's convergence statistic (O-V2), so
   moving the window to cover it is a separate case and not a widening of this one. The 32-bit
   neighbour entry stays covered against the specification by the ospf module's own packet tests.
8. **The whole bring-up phase** - the database exchange packets, their sizes and counts. The
   window opens at 60.005 s and the exchange is over by ~35 s in every run. The case's traffic
   comparison therefore says nothing about Database Description, Link State Request or unicast LS
   Update packets; our own per-type series record them (18 DD and 4 LSR writes at r1 in seed 1),
   and the reference's probe list collects the totals, but the 2026-12-10 capture converted only
   the four compared patterns.

## Re-deriving the numbers

A fresh capture is `netlab-validate capture-reference ospf-convergence`. Re-deriving them from the
staged converter output needs no VM:
`netlab-validate parse-export --case ospf-convergence --out <file> <the ten staging files>`.

The capture of 2026-12-10 came in the second way, and the reason is worth stating because it is
the reason the VM is usable at all on this machine: `capture-reference` makes one winrun round
trip per converter invocation, which is six per seed and sixty for this case's seed list, each one
queued behind every other agent's job on a VM that runs one batch at a time. The assembler
`nlospf_capture.sh` (beside the generator, outside this repository) builds **one** batch file per
group of five seeds, so the whole capture is two jobs. The commands inside it are the same
commands, its staging files carry the same provenance block - it calls `nl_stage_header` out of
this repository's own `sim/tools/opnet/lib.sh`, so the two cannot drift - and the reference file it
feeds carries the same `meta` lines, because `parse-export --case` now writes the case-dependent
provenance that only `capture-reference` used to write (`add_case_provenance`, pinned by
`tests/test_vm.cpp`). Staging: `~/netlab-oracles/opnet/ospf-convergence/staging/`, ten
`seed-<n>.txt`, ten `rtable-seed-<n>.txt` and `rtable-intact.txt`.

The reference file in the repository is the **re-capture** of the same afternoon
(`nlospff_capture.sh`, result sets deleted from the VM afterwards), made for two reasons: the
staging files now declare the run's `-duration`, so the guard described above actually covers this
capture, and the fifth subnet's addresses needed the extra intact run. It is the same measurement:
every one of the ten staged bodies came out **byte for byte identical** to the morning's, so
`opnet.ref` differs from the first capture only in `meta exported`, `meta command` and the new
`meta run-duration`. Independently, the scenario itself was regenerated from the generator source
under a throwaway name and run at seed 1: its four series are byte for byte the staged ones, so
the generator in `~/netlab-oracles/opnet/ema/src/` is the provenance of the scenario in the VM and
not merely believed to be.
