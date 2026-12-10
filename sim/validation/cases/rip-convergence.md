# Case notes: `rip-convergence`

The project's first routing-protocol comparison. Everything here is the long form of the
justification; the case itself is `sim/modules/validate/src/case_rip_convergence.cpp` and the
numbers are in `sim/validation/reference/rip-convergence/{analytic,opnet}.ref`.

**Clean-room rule**: the reference simulator's scenario is built by a program that lives *outside*
this repository (`~/netlab-oracles/opnet/ema/src/nlrip.em.c`), and no model, probe, result or
export file of it enters here. What is below is measured numbers with their provenance and the
recipe in our own words.

## What the case is

Five pure serial routers `r0..r4` in a line. Link *k* (k = 1..4) joins `r(k-1)` and `r(k)`; RIP
runs on every connected interface with the reference model's shipped defaults. At 60 s link 2 -
the one between `r1` and `r2` - fails, which partitions the line into `{r0, r1}` and
`{r2, r3, r4}`. The measurement window `[150.005, 330.005)` s sees the post-break steady state
only.

Four things are compared, which is what the case exists to do:

1. **the metric for every prefix on every router at three instants** - converged before the
   break, mid-break while the poisoned routes are still held, and final - 60 numbers, each a
   metric in a forwarding table, each of which has to agree **exactly**;
2. **the number of RIP updates sent and received** in the window, per router;
3. **the traffic RIP generates**, in bits/s, globally and as delivered;
4. **when each router's table reached the converged state** - the only statistic of this case
   that is a distribution rather than an exact number.

The middle snapshot is the one that makes the **re-convergence** comparable, and it was added
second (2026-12-10) after the first version of this case concluded, wrongly, that the reference
publishes nothing about it. It does: a router that hears about the break re-installs the prefix at
metric 16 and holds it for the route timeout, so for 60 s after the break the propagation of the
failure is visible as a *table* rather than only as an event. See "the poisoned snapshot" below.

## Verdict (2026-12-10, 20 seeds a side)

`netlab-validate run rip-convergence`: **72 pass, 0 fail, 0 inconclusive, 0 without reference.**

| quantity | theory | reference | ours |
|---|---|---|---|
| RIP traffic sent | 99.2 bit/s | 99.2 | 99.2 |
| RIP traffic delivered | 70.4 bit/s | 70.4 | 70.4 |
| messages sent, `r0` / `r1` / `r3` | 6 / 12 / 12 | 6 / 12 / 12 | 6 / 12 / 12 |
| messages received, `r0` / `r4` | 6 / 6 | 6 / 6 | 6 / 6 |
| 60 routing-table metrics, three snapshots | see `analytic.ref` | identical | identical |

Every one of those 67 numbers has **zero variance on both sides across all 20 seeds**, so each is
an exact comparison against the band and not a statistical one. They also equal the closed form:
all 67 `value` lines of `analytic.ref` match the reference simulator's own measured numbers to
within 1e-9 on every seed (checked by
`sim/modules/validate/tests/test_cases.cpp` for the theory side and by the script in this case's
capture notes for the reference side). Theory, them and us are the same numbers.

The 68th to 72nd are the convergence times, below.

## Every parameter, and why it has that value

| parameter | our side | reference side | why they correspond |
|---|---|---|---|
| routers | `routers` 5 | 5 `slip8_gtwy_adv` nodes | five is the smallest line in which a break leaves a *multi-hop* route standing on both sides of the partition (`r2 -> 192.0.3.0/24` at metric 1 and `r4 -> 192.0.2.0/24` at metric 1 survive), so "the break was localised" is a thing the data can say |
| topology | one stream pair per link between `ip` modules | `PPP_DS3` duplex point-to-point links | a line, not a ring or a mesh: with one path per prefix the converged metric is a pure hop count with no tie-breaking, and a disagreement cannot hide behind equal-cost choice |
| link rate | `link_rate_bps` 44736000 | `data rate` 44736000 | set explicitly on both; it is the DS3 rate the link model is named for. It affects nothing compared here - a RIP message is at most 512 bits and the window is 180 s - and is pinned only so neither side can be running an unstated default |
| link delay | `link_delay_s` 0 | `delay` 0, set **numerically** | the reference's point-to-point `delay` may be the symbol `Distance Based`, which would compute a propagation delay from the nodes' grid positions. Set to 0 it cannot, so the geometry of the reference scenario is decoration and our zero-delay streams are the same link |
| addressing | `192.0.(k-1).0/24` on link *k* | IP auto-addressing | **measured, not assumed**: the reference numbers its links from ZERO in creation order, so its first link is `192.0.0.0/24`. Our link numbering stays 1-based and the third octet is `k-1`. The two sides must agree here or a prefix names a different link on each and the whole table comparison is meaningless - this was wrong in the first draft of the case and the capture is what caught it |
| interface names | `IF0` / `IF1` | `IF0` / `IF1` | so a route's outgoing interface needs no translation table. `r(k-1)` faces `r(k)` on `IF1` |
| RIP parameters | set explicitly: Version 1, split horizon with poison reverse, cost 1, update interval 30 s, start time uniform(5, 10) s, triggered-update delay uniform(1, 5) s | **nothing is configured**: every RIP and IP attribute is a shipped default | this is the point of the case, not a shortcut. The reference side is deliberately left untouched so that what is compared is its own defaults; our side writes those same values down explicitly, where they can be read and argued with |
| break | `break_link` 2, `break_time_s` 60 | one `Failure Recovery` controller node, one Link Failure/Recovery row: link `l1` fails at 60 s | `l1` is the second link created, which is our link 2 (`r1`-`r2`). A duplex link failure takes both interfaces down at the same instant, which is what our two `post_iface_event` calls do |
| pre-break snapshot | `snapshot_s` 50 | a **second run** of the same seed at `-duration 50` | the OT report is written at the end of the simulation and nowhere else, so the pre-break table needs its own run. The short run is bit-for-bit the first 50 s of the long one: every preference is identical but the duration. 50 s is after convergence (the latest install time measured over 20 seeds is 18.3 s) and before the break |
| poisoned snapshot | `poison_snapshot_s` 95 | a **third run** of the same seed at `-duration 95` | the centre of the interval in which every router, on every seed, holds the full poisoned state. Its lower edge is `break + 2 x 5` = 70 s, the latest the news can reach the furthest router (two hops, each delayed by at most the 5 s triggered-update bound); its upper edge is `break + 1 + 60` = 121 s, the earliest a flush timer can fire (the fastest possible arrival plus the 60 s route timeout). Both edges are **measured**, not assumed - see below - and `tests/test_cases.cpp` asserts that 95 lies between them, so a later change to the timers cannot quietly move the snapshot out of the window |
| window | `warmup_s` 150.005, `duration_s` 330.005 | `-duration 330.005`, the harness reduces | 180 s = exactly six update intervals, so the message count per router is exact however the random start times fall; the break is at 60 s and the last poisoned route is flushed by about 130 s, so the window sees the post-break steady state only. Neither edge can fall on an update instant (those are `start_i + 30k` with `start_i` continuous), and the 5 ms offset keeps both edges off whole seconds |
| seeds | 20, fixed in the case | the same 20, passed as `-seed` | chosen before any result was looked at and never changed since. For the 47 exact numbers they prove there is no seed on which either side differs; for the convergence times they are the sample |

### What could not be made to correspond, and what it costs

* **The random number streams.** The two simulators do not share one, and nothing makes seed 1
  mean the same thing on both. For the 47 exact quantities this costs nothing - they do not depend
  on the draws at all, which is why the case was built around them. For the convergence times it
  means the comparison can only be distributional, and with 20 seeds that is a weak claim (below).
* **The reference's own RIP attribute *values* are read from its defaults, not stated by us.** We
  set ours explicitly to what `sim/docs/spec-rip.md` records those defaults to be. If one of them
  were wrong in our spec, this case would not detect it through the exact numbers - the hop counts
  and the message sizes do not depend on the timers. It *would* show in the convergence times,
  which is a second reason to compare them even though the band is weak.
  **Two of them are no longer assumed.** The poisoned snapshot measures the reference's own
  **triggered-update delay** - uniform(1, 5) s, one independent draw per hop, confirmed to within
  0.9 standard errors on the mean and 5 % on the standard deviation (table below) - and its
  **route timeout**: a route poisoned at 61.807 s on seed 1 is in the table at 120 s and gone at
  122 s, so the timer is 60 s to better than 2 s, and `r3`'s and `r4`'s flushes land where the
  same 60 s predicts. Both are values our side sets explicitly, and both now have a measurement
  behind them rather than a spec assertion.
* **`RIP Sim Efficiency` must be disabled on the reference side** (`-"RIP Sim Efficiency" 0`).
  Enabled - its shipped default - it sets both route timers to 1e100 and stops the update chain at
  65 s, so a 330 s capture would come back silent. Our side has no such mode, so there is nothing
  to correspond to: this is the reference being told to behave like a RIP implementation for the
  whole run rather than only until its tables settle.
* **The reference's `ip` module writes nothing anywhere a batch run can read unless
  `IP Routing Table Export/Import` is 1.** That is a capture preference, not a model parameter;
  it does not change the simulation.

## The poisoned snapshot: what the break looks like while it is still visible

The first version of this case compared the table before the break and the table at the end of the
run, and concluded that the re-convergence itself could not be timed because it is "almost
entirely withdrawal". That was wrong, and a duration grid on the reference side is what showed it.
Seed 1, durations 68, 100, 112, 116, 118, 120, 122, 124, 126, one run each (about 0.8 s of VM time
apiece), reading the forwarding table of all five routers out of every run:

* a router that **hears** about the break installs the prefix **again**, at metric 16, and the OT
  report's `InsertTime` is the instant the triggered update arrived - `r0` 61.807 s, `r3`
  64.828 s, `r4` 67.557 s, i.e. the break plus one delay per hop;
* that entry is flushed **exactly 60 s after it was poisoned**: `r0`'s is present at 120 s and
  absent at 122 s, `r3`'s absent at 126 s, `r4`'s still present at 126 s;
* the two routers that own an end of the broken link - `r1` and `r2` - never show a metric-16 row
  at all. They saw their own interface go down and **deleted** what they had learned through it.

So for the whole interval `[70, 121]` s every router holds a complete, static, poisoned table, and
a snapshot inside it can be read on both sides. That is 20 more exact comparisons, and they are
the strongest statement this case makes about the re-convergence, because the final table has
already lost the distinction they rest on: **16 means the table still holds the prefix and knows
it is unreachable, -1 means the table does not hold it at all.** The final table shows -1 either
way.

What both sides show at 95 s, on all 20 seeds, with no variance on either side:

| router | `192.0.0.0/24` | `192.0.1.0/24` | `192.0.2.0/24` | `192.0.3.0/24` |
|---|---|---|---|---|
| `r0` | 0 | 16 | 16 | 16 |
| `r1` | 0 | - | - | - |
| `r2` | - | - | 0 | 1 |
| `r3` | 16 | 16 | 0 | 0 |
| `r4` | 16 | 16 | 1 | 0 |

(`-` is "no route", reported as -1.) The shape of that table is the whole of RIP's reaction to a
failure in one picture: the dead link's own prefix gone at both of its routers, the far side
poisoned at everyone who was told and simply gone at the two who found out for themselves, and
`r2 -> 192.0.3.0/24` and `r4 -> 192.0.2.0/24` untouched at metric 1 because the break was
localised. It is a closed form (`rip_metric_poisoned`), recomputed a second way by
`tests/test_cases.cpp`, measured on the reference side and reproduced by ours.

### The re-convergence jitter, measured

The same capture measures the distribution the re-convergence time is drawn from, which is worth
stating on its own because it is what any future comparison of that time would be judged against.
The quantity is the latest post-break install time minus the break instant; the update start times
drop out of it entirely, because the detector reacts to its own interface going down and every hop
after that adds one triggered-update delay:

| router | hops | measured mean | measured sd | observed range | theory: sum of *h* uniform(1, 5) |
|---|---|---|---|---|---|
| `r0` | 1 | 3.047 s | 1.206 | [1.019, 4.970] | mean 3.000, sd 1.155, support [1, 5] |
| `r3` | 1 | 3.050 s | 1.117 | [1.277, 4.828] | mean 3.000, sd 1.155, support [1, 5] |
| `r4` | 2 | 5.691 s | 1.665 | [2.900, 8.436] | mean 6.000, sd 1.633, triangular on [2, 10] |

Every mean is within 0.9 standard errors of the closed form, both one-hop standard deviations are
within 5 % of it, and the one-hop samples nearly span `[1, 5]` without leaving it. So the
distribution is identified, not merely bounded: **the jitter at *h* hops is the sum of *h*
independent uniform(1, 5) s draws.** `r4`'s mean sits 0.83 standard errors low, which is what a
sample of 20 from a triangular distribution does.

Our side cannot be put in that table, and the reason is a disagreement rather than a missing
measurement: issue **R-V2** in `sim/docs/rip.md`. See "what is NOT compared" below.

## The convergence times: the one statistic that is a distribution

Read identically on both sides: the **latest install time over the routes RIP owns** in the
pre-break table, which is the instant that router's table last changed. On the reference side it
comes from the `InsertTime` column of the OT forwarding-table export; on ours, from our own FIB's
per-route insert times.

Measured, 20 seeds a side:

| router | reference mean | our mean | difference | reference sd | our sd |
|---|---|---|---|---|---|
| `r0` | 13.088 s | 12.442 s | -4.9 % | 2.918 | 1.749 |
| `r1` | 10.270 s | 10.153 s | -1.1 % | 2.135 | 1.812 |
| `r2` |  8.288 s |  8.635 s | +4.2 % | 1.383 | 0.900 |
| `r3` |  9.641 s | 10.205 s | +5.8 % | 2.342 | 1.758 |
| `r4` | 11.955 s | 12.585 s | +5.3 % | 2.870 | 2.661 |

All five are equivalent inside the declared band; the largest absolute difference of means is
0.63 s.

**The band, and that it was fixed before the result was looked at.** 2.5 s absolute, sized from
the measured spread of the **reference side alone**: its per-router sd runs from 1.38 s (`r2`, the
middle router, which hears from both directions) to 2.92 s (`r0`, three hops from the far end).
With n = 20 per side a difference of means is resolvable to about
`t * sqrt(2) * sd / sqrt(20) = 2.02 * 1.414 * 2.92 / 4.47 = 1.87` s at the worst router, so any
band below that would make the case inconclusive by construction rather than by evidence. 2.5 s is
1.34x that figure and half the 5 s width of the update-start window that generates the spread.

It is a weak claim and the case says so in its own comment: it can detect a mean that is off by
more than half an update-start window, and nothing finer. What would strengthen it is more seeds -
the resolution falls as `1/sqrt(n)` and a reference run of this scenario costs about 0.02 s of VM
time - not a narrower band.

**The spread, however, is not obviously the same**, and that is written up as issue R-V1 in
`sim/docs/rip.md`: our standard deviation is smaller than the reference's at **all five** routers,
by ratios 0.60, 0.85, 0.65, 0.75, 0.93. The means agree; the variances may not.

## The reference side: CAPTURED (2026-12-10)

Built by program, never in the GUI: `~/netlab-oracles/opnet/ema/src/nlrip.em.c`, compiled in the
VM with `op_mkema -m nlrip` and run as

    nlrip.dev32.i0.em.x NLRIP5 5 44736000 0 1 60

(base name, routers, link data rate bit/s, link delay s, break link index **0-based**, break time
s). It writes `NLRIP5.nt.m` and `NLRIP5.pb.m` under the one base name, so `-probe NLRIP5` finds
the probes. Every file it or the capture makes starts with `NLRIP`, because the model directory is
shared with other agents.

The capture is `~/netlab-oracles/opnet/ema/src/nlrip_capture.sh`, which builds one batch file per
group of seeds instead of one VM round trip per conversion, and runs **each seed twice** - at
330.005 s for the statistics and the post-break table, at 50 s for the pre-break table - because
the OT report is written at the end of the simulation and nowhere else. The third snapshot is
`nlrip_poison_capture.sh` beside it: one more run per seed at 95 s, 20 runs in two batches, about
0.8 s of VM time each. Its header comment records the duration grid that fixed 95 s and what that
grid measured.

Two channels, because a routing table is not a statistic:

* the seven vector statistics come through the probe route (`-probe NLRIP5`, `capture mode
  "normal"` on every probe) and `op_cvov -vector_data`, one invocation per pattern;
* the forwarding tables come from the OT report that every `ip` module writes when
  `-"IP Routing Table Export/Import" 1` is passed, converted with `op_res_to_xml` and parsed
  offline by `netlab-validate parse-rtables`.

Re-deriving the numbers needs no VM:

    netlab-validate parse-export  --case rip-convergence --out <f> <the 20 seed-*.txt>
    netlab-validate parse-rtables --case rip-convergence --merge --out <f> <the 60 rtable-*.txt>

reproduces every line of the checked-in `opnet.ref`, so a parser fix re-applies to the old capture
for free.

### The trap this case paid for

**A result-set name decides whether the converter writes anything at all.** With `-net_name
NLRIP5`, a result set called `NLRIP5-s<seed>` - the name the harness's own `fetch_reference.sh`
would build - makes `op_cvov` export **nothing**: no file, no diagnostic, exit status 0, in both
`-vector_data` and `-vector_header` mode, from a container an otherwise identical run had just
produced. `NLRIP5s<seed>` and `NLRIP5_s<seed>` export normally. It cost three complete captures to
find, and it was found only because the routing-table channel kept working while the statistic
channel silently produced empty files. The eth case's `NETLAB-ethcoax4-s1` *does* work, so one
hyphen is not the whole rule and the trigger is **not** characterised - see
`sim/docs/validation.md` section 14. The capture script uses the underscore form and says why.

## What is NOT compared, and why

* **The re-convergence *time*.** It is published on the reference side, it is measured above, and
  it is still not compared - because of a disagreement in what the number *means*, written up as
  issue **R-V2** in `sim/docs/rip.md`. In one line: when a triggered update replaces a route with
  a poisoned copy of itself, the reference treats that as a new install and re-stamps
  `InsertTime`, while our FIB updates the entry in place and keeps the original stamp. Seed 1,
  `r0 -> 192.0.2.0/24`, the same route of the same router: their 95 s table says 61.807 s, ours
  says 13.111 s - and 13.111 s is exactly what our own 50 s table says, which is the proof that
  ours is answering the other question. Both sides are self-consistent; the two numbers are not
  the same quantity, and running a t-test between them would be testing two definitions against
  each other rather than two simulators.

  So the harness compares the poisoned **metrics** - all 20, exact, and they agree - and leaves
  the timing out. Making it comparable means giving `ip::RouteEntry` a last-changed time beside
  its install time, which is a change to the IP module and not to this case; it is deliberately
  not done here, because a disagreement found by a validation case must not be filed away by
  editing the thing it was found in.

  What the case *does* establish about the re-convergence, and it is now a good deal more than
  nothing: both simulators pass through the **same** intermediate table while the break is
  propagating, including which routers poison and which delete; both reach the **same** final
  table; and both are in the post-break *steady state* for the whole 180 s window - the traffic
  figure 99.2 bit/s is a closed form **of the post-break tables** (the bits in a round are
  32 + 160 x entries per message), exactly reproduced on both sides over six whole update rounds.
  A router whose table was still settling after 150 s would send a message of a different size and
  the figure would not be 99.2 on that side. So the sequence of events agrees, the result agrees,
  and what is missing is one clock reading on our side.
* **The reference's own `RIP.Router Convergence Duration` and `RIP.Router Convergence Activity`
  statistics.** They exist, they are collected by the probe list, and they are not compared,
  because what they count is not established: over a 330 s run the duration series carries 3 to 4
  samples per router, mostly 0 to within 1e-14 and occasionally a figure of a few seconds, which
  does not match any definition of convergence time this case can state. Comparing a statistic
  whose definition we are guessing at would be worse than leaving it out. Characterising them is
  the other obvious next increment.
* **The insert times of individual routes**, as opposed to the latest one per router. They are in
  the capture and could be compared one by one, but a per-route install time is the same random
  quantity measured 1 to 3 times per router, so it adds correlated samples, not independent ones -
  the per-router reduction is the honest unit.
* **Anything about the `Load`/`throughput` of the links.** RIP generates ~100 bit/s on a 44.736
  Mbit/s link; a link statistic here would compare two numbers that are zero to five digits.
