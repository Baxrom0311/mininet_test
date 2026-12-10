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
4. **when each router's table reached the converged state** - the five statistics of this case
   that are distributions rather than exact numbers, of which one (`r2`'s) also has a closed
   form of its own.

The middle snapshot is the one that makes the **re-convergence** comparable, and it was added
second (2026-12-10) after the first version of this case concluded, wrongly, that the reference
publishes nothing about it. It does: a router that hears about the break re-installs the prefix at
metric 16 and holds it for the route timeout, so for 60 s after the break the propagation of the
failure is visible as a *table* rather than only as an event. See "the poisoned snapshot" below.

## Verdict (2026-12-10, 60 seeds a side)

`netlab-validate run rip-convergence`: **72 pass, 0 fail, 0 inconclusive, 0 without reference.**

Sixty, and not the twenty this case shipped with, for a measured reason: at twenty runs a side the
verdict of the five convergence-time comparisons **changed with the seed list** (three captures of
the same scenario, 20 runs each, gave `r4` means of 11.96, 12.94 and 13.62 s; the third left one
comparison inconclusive). The arithmetic was always available - with the measured spreads, a 2.5 s
band and 20 runs a side can conclude equivalence only while the observed difference stays under
1.05 s - and `sim/docs/validation.md` section 12.2 records the whole episode, including that the
seed list was replaced once because the old one was an arithmetic progression and therefore a
lattice in the reference's own draws (section 12.1). The band was never moved.

| quantity | theory | reference | ours |
|---|---|---|---|
| RIP traffic sent | 99.2 bit/s | 99.2 | 99.2 |
| RIP traffic delivered | 70.4 bit/s | 70.4 | 70.4 |
| messages sent, `r0` / `r1` / `r3` | 6 / 12 / 12 | 6 / 12 / 12 | 6 / 12 / 12 |
| messages received, `r0` / `r4` | 6 / 6 | 6 / 6 | 6 / 6 |
| 60 routing-table metrics, three snapshots | see `analytic.ref` | identical | identical |

Every one of those 67 numbers has **zero variance on both sides across all 60 seeds**, so each is
an exact comparison against the band and not a statistical one. They also equal the closed form:
all 67 `value` lines of `analytic.ref` match the reference simulator's own measured numbers to
within 1e-9 on every seed (checked by
`sim/modules/validate/tests/test_cases.cpp` for the theory side and, for the reference side, by
`tests/test_cases.cpp` again - "the rip case's captured reference is paired with its seeds and
exact on every one" reads `opnet.ref` and checks each sample, not the mean). Theory, them and us
are the same numbers.

They are also the same numbers across two *different reference captures*. The seed list was
replaced on 2026-12-10 and the reference re-captured from scratch over disjoint seeds; all 67
came out **bit-identical** to the first capture, per seed. Two captures, two seed lists, one set of
numbers: that is the strongest statement this case makes, and it is the one that justifies calling
these comparisons exact rather than statistical.

The 68th to 72nd are the convergence times, below.

### How many independent quantities is 67?

Not 67, and the case should not be read as if it were. The honest decomposition:

* **Three forwarding tables, compared cell by cell.** 60 of the numbers are the 20 (router,
  prefix) cells of each of three snapshots. Within one snapshot the cells are not independent
  draws - they are one table, and the table is a deterministic function of the topology, the
  break and RIP's rules - so what is really compared is *three tables*, each in full. The reason
  to compare every cell rather than a digest is that a single wrong cell is the failure mode:
  an over-propagated poison, a surviving route on the far side of a partition, a connected route
  that stayed after its interface died. All three tables are read from the reference's own OT
  export, and all three agree in every cell on every seed.
* **One cross-channel check, worth more than its five numbers.** The two global bits/s figures
  and the five message counts ARE an arithmetic image of the post-break table plus the
  message-size rule (32 + 160 x entries) - the case says so in `analytic.ref`'s `meta traffic`.
  What makes them non-trivial is the *channel*: they come out of the reference's probe-collected
  vector statistics, while the tables come out of its OT report. The same scenario is measured
  twice through two unrelated export paths, and the bits agree with the tables. A table read
  correctly and a traffic figure read correctly cannot both be wrong in the same direction by
  accident.
* **Five random quantities**, the convergence times, of which `r2`'s now has a closed form of its
  own (below). These five are also not independent of each other: one run's five numbers share
  that run's five start-time draws.

So: three complete tables, one independent cross-channel confirmation of them, and five timing
distributions of which four have no closed form. That is what this case establishes - not 67
unrelated agreements.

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
| pre-break snapshot | `snapshot_s` 50 | a **second run** of the same seed at `-duration 50` | the OT report is written at the end of the simulation and nowhere else, so the pre-break table needs its own run. The short run is bit-for-bit the first 50 s of the long one: every preference is identical but the duration. 50 s is after convergence, with a margin that is measured on both sides rather than assumed: the latest install time over the reference's 60 runs is 18.21 s (`r0`, seed 4944) and over 1000 runs of ours 19.22 s, against a hard upper bound of 10 s of start time plus three triggered-update delays of at most 5 s = 25 s |
| poisoned snapshot | `poison_snapshot_s` 95 | a **third run** of the same seed at `-duration 95` | the centre of the interval in which every router, on every seed, holds the full poisoned state. Its lower edge is `break + 2 x 5` = 70 s, the latest the news can reach the furthest router (two hops, each delayed by at most the 5 s triggered-update bound); its upper edge is `break + 1 + 60` = 121 s, the earliest a flush timer can fire (the fastest possible arrival plus the 60 s route timeout). Both edges are **measured**, not assumed - see below - and `tests/test_cases.cpp` asserts that 95 lies between them, so a later change to the timers cannot quietly move the snapshot out of the window |
| window | `warmup_s` 150.005, `duration_s` 330.005 | `-duration 330.005`, the harness reduces | 180 s = exactly six update intervals, so the message count per router is exact however the random start times fall; the break is at 60 s and the last poisoned route is flushed by about 130 s, so the window sees the post-break steady state only. Neither edge can fall on an update instant (those are `start_i + 30k` with `start_i` continuous), and the 5 ms offset keeps both edges off whole seconds |
| seeds | 60, fixed in the case: pi's first sixty four-digit decimal blocks | the same 60, passed as `-seed` | **not** an arithmetic progression, and that is the whole point: the reference's seeding is affine in the seed, so evenly spaced seeds make each router's start-time draw an arithmetic progression modulo its own support - a lattice rather than a sample (`sim/docs/validation.md` 12.1, which also records the list being declared and committed before its draws were measured, and a transcription slip in four of the first twenty that was disclosed rather than quietly fixed). `ValidationCase::validate()` now refuses an arithmetic seed list for any case with a reference scenario. For the 67 exact numbers the seeds prove there is no seed on which either side differs; for the convergence times they are the sample, and sixty is the number the power calculation in 12.2 asks for |

### What could not be made to correspond, and what it costs

* **The random number streams.** The two simulators do not share one, and nothing makes a seed
  mean the same thing on both. For the 67 exact quantities this costs nothing - they do not depend
  on the draws at all, which is why the case was built around them. For the convergence times it
  means the comparison can only be distributional, and *how* weak a claim that is was measured
  rather than guessed: at 20 runs a side the verdict moved with the seed list, so the sample is
  sixty a side and the resolution is stated below with its arithmetic.
* **The reference's own RIP attribute *values* are read from its defaults, not stated by us.** We
  set ours explicitly to what `sim/docs/spec-rip.md` records those defaults to be. If one of them
  were wrong in our spec, this case would not detect it through the exact numbers - the hop counts
  and the message sizes do not depend on the timers. It *would* show in the convergence times,
  which is a second reason to compare them even though the band is weak.
  **Two of them are no longer assumed.** The poisoned snapshot measures the reference's own
  **triggered-update delay** - uniform(1, 5) s per hop at one hop, within 1.0 standard error on
  the mean and 2 % on the standard deviation over the case's sixty seeds (table below) - and its
  **route timeout**: on the duration grid that fixed the snapshot instant, a route poisoned at
  61.807 s is in the table at 120 s and gone at 122 s, so the timer is 60 s to better than 2 s,
  and `r3`'s and `r4`'s flushes land where the same 60 s predicts. (That grid ran on seed 1 of the
  FIRST capture - a seed this case no longer uses. It is a measurement of a timer, not of a
  sample, and it is not re-run; what the current capture adds is that all sixty of its poisoned
  tables hold the complete poisoned state at 95 s, which is the same interval claim at sixty-fold
  the evidence.) Both are values our side sets explicitly, and both now have a measurement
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
Seed 1 of the first capture, durations 68, 100, 112, 116, 118, 120, 122, 124, 126, one run each
(about 0.8 s of VM time apiece), reading the forwarding table of all five routers out of every
run:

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

What both sides show at 95 s, on all 60 seeds of the current capture and on all 20 of the first
one, with no variance on either side:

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

Re-measured over the case's sixty seeds (the first capture's twenty are in the table below it, so
the two can be compared):

| router | hops | measured mean | measured sd | observed range | theory: sum of *h* uniform(1, 5) | mean vs theory |
|---|---|---|---|---|---|---|
| `r0` | 1 | 2.848 s | 1.172 | [1.044, 4.925] | mean 3.000, sd 1.155, support [1, 5] | -1.01 se |
| `r3` | 1 | 2.954 s | 1.154 | [1.005, 4.978] | mean 3.000, sd 1.155, support [1, 5] | -0.31 se |
| `r4` | 2 | 5.726 s | 1.425 | [2.298, 9.154] | mean 6.000, sd 1.633, triangular on [2, 10] | -1.49 se |

and over the first capture's twenty seeds: `r0` 3.047 (sd 1.206), `r3` 3.050 (1.117), `r4` 5.691
(1.665).

**At one hop the distribution is identified**, not merely bounded: both means are inside 1.1
standard errors of 3.000 s, both standard deviations inside 2 % of 1.155, and the 160 one-hop draws of the two
captures (two routers x eighty seeds) span [1.005, 4.978] without once leaving the support. So the triggered-update delay is
uniform(1, 5) s with one independent draw per hop - a default our spec had only asserted.

**At two hops the agreement is weaker and the case says so.** `r4`'s mean is 0.27 s below the
sum-of-two prediction (1.5 standard errors) over sixty runs and was 0.31 s below it (0.8 se) over
the first twenty, and its standard deviation is 13 % below the triangular's 1.633. Neither gap is
significant and both point the same way, so what is established at two hops is "consistent with
the sum of two independent draws", not "measured to be". The test that would separate the two is
a longer line: a six-router scenario puts a router three hops out, where a per-hop deficit of
0.1-0.3 s would show up at three times the size. That costs one EMA run and is the obvious next
increment; it is NOT folded into this case, because this case's five-router line is what its
sixty captured runs are of.

Our side cannot be put in that table, and the reason is a disagreement rather than a missing
measurement: issue **R-V2** in `sim/docs/rip.md`. See "what is NOT compared" below.

## The convergence times: the five statistics that are distributions

Read identically on both sides: the **latest install time over the routes RIP owns** in the
pre-break table, which is the instant that router's table last changed. On the reference side it
comes from the `InsertTime` column of the OT forwarding-table export; on ours, from our own FIB's
per-route insert times.

Measured, 60 seeds a side (`netlab-validate run rip-convergence` prints exactly these):

| router | reference mean | our mean | difference | reference sd | our sd | difference-test p | equivalence p |
|---|---|---|---|---|---|---|---|
| `r0` | 12.303 s | 12.000 s | -0.302 s | 2.683 | 2.650 | 0.536 | 7.6e-06 |
| `r1` |  9.754 s |  9.550 s | -0.204 s | 1.876 | 1.961 | 0.561 | 7.8e-10 |
| `r2` |  8.559 s |  8.012 s | -0.547 s | 1.034 | 1.277 | 0.011 | 1.0e-15 |
| `r3` | 10.164 s |  9.588 s | -0.576 s | 1.784 | 1.964 | 0.095 | 6.7e-08 |
| `r4` | 12.680 s | 12.205 s | -0.475 s | 2.517 | 2.838 | 0.334 | 3.4e-05 |

All five are equivalent inside the declared band; the largest absolute difference of means is
0.576 s.

### `r2` is not a bare distribution: it has a closed form, and both sides match it

`r2` is one hop from both neighbours and the first update either neighbour sends carries that
neighbour's connected prefix, so `r2`'s reduction is `max(start[r1], start[r3])` **provided** a
route is installed the instant the update carrying it arrives. On the reference side that proviso
is measured: over the twenty seeds whose start-time draws were also measured, `r2`'s install time
minus the sending neighbour's own first-send instant is `n = 40, mean +0.00012 s, sd 0.00036 s,
worst |lag| 0.00054 s` - zero to the last digit the `InsertTime` column prints. So the
distribution is the maximum of two independent uniform(5, 10) draws:

| | mean | sd |
|---|---|---|
| closed form | 8.3333 s | 1.1785 |
| reference, n = 60 | 8.559 (+1.69 se) | 1.034 |
| ours, n = 60 | 8.012 (-1.95 se) | 1.277 |

Both sides straddle the same third number. That value is in `analytic.ref` and is recomputed from
the case parameters by `tests/test_cases.cpp`, so it is a comparison against theory and not only
against the reference simulator - which is what makes `r2` the strongest of the five. The other
four have no closed form: they depend on where in the 30 s update cycle each hop's news lands,
and on triggered updates.

### The band, the power, and what the two can and cannot say

**The band is 2.5 s absolute and has never moved.** Its provenance is now auditable rather than
asserted, which is the point finding 5 of the 2026-12-10 review made:

* it was written down in commit `b8e67a1`, before the first capture's convergence numbers existed,
  and it is unchanged through two complete re-captures and a seed-list replacement - including the
  one re-capture whose 20-run reading would have been *improved* by widening it. The git history,
  not this paragraph, is the evidence: `git log -S'absolute = 2.5'`;
* the number itself is the power bound and nothing else: at the first capture's measured reference
  spread, `t * sqrt(2) * sd / sqrt(20) = 2.02 * 1.414 * 2.92 / 4.47 = 1.87` s was the resolution
  of a difference of means at the worst router, and a band below that would have made the case
  inconclusive by construction. 2.5 s is 1.34x that, and half the 5 s width of the start-time
  window that generates the spread;
* **every standard deviation it was derived from is recomputable from `opnet.ref` alone.** That
  file carries one `sample` line per seed per statistic, not just the mean, so a reviewer can
  recompute the reference's spread, the band and this whole paragraph from the checked-in numbers
  without the VM. (The review asked for the sds in `meta` lines; they would be a second, weaker
  copy of data the file already holds exactly.)

**What the band can decide, measured.** With 60 runs a side and the spreads above, the equivalence
test concludes only while the observed difference stays inside `2.5 - t * se`:

| router | se of the difference, n = 60 | decidable while \|d\| < | observed \|d\| |
|---|---|---|---|
| `r0` | 0.487 | 1.69 s | 0.302 |
| `r1` | 0.351 | 1.92 s | 0.204 |
| `r2` | 0.213 | 2.15 s | 0.547 |
| `r3` | 0.344 | 1.93 s | 0.576 |
| `r4` | 0.491 | 1.69 s | 0.475 |

At twenty runs a side those limits were 1.04 to 1.89 s, and the case HIT one of them: a 20-run
capture over the corrected seed list put `r4`'s difference at 1.70 s and the comparison came back
`inconclusive`. Sixty runs took the same difference to 0.475 s. The lesson is in
`sim/docs/validation.md` 12.2 and it is the opposite of the one the first version of this case
drew: the weak part was never the band, it was the number of replications behind it.

**What is left open.** All five differences have the same sign - our tables settle 0.20 to 0.58 s
*earlier* than theirs at every router - and at `r2` that difference is resolvable (p = 0.011)
though far inside the band. The five are not independent (one run's five numbers come from the
same five start draws), so five-of-five is not a 1-in-32 coincidence. It is recorded with its
numbers as issue **R-V1** in `sim/docs/rip.md`, which also records what replaced that issue's
original claim: "our spread is narrower at all five routers" was measured on a reference sample
that was a seed lattice, and with a proper sample our spread is the *larger* one at four of the
five.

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
`nlrip_poison_capture.sh` beside it: one more run per seed at 95 s, about 0.8 s of VM time each.
Its header comment records the duration grid that fixed 95 s and what that grid measured. Both
scripts take their seed list from `NLRIP_SEEDS` and default to the case's.

**Three captures exist, and the checked-in one is the third.** The first was over 1, 9001, ...,
153001 and was discarded as a reference - not because its numbers were wrong (all 67 exact ones
are bit-identical to the current capture) but because an arithmetic seed list makes the
reference's own start-time draws a lattice (`sim/docs/validation.md` 12.1). The second was 20
seeds of the current list; the third extends it to 60 by the same rule, for the power reason in
12.2. Its staging files are in `~/netlab-oracles/opnet/ema/refroot/rip-convergence/staging-pi/`
(240 files: one statistics export and three routing tables per seed), the first capture's are in
`staging/` beside them, and the start-time draws that the seed list was checked against are in
`startdraw/`. 180 reference runs stand behind the current `opnet.ref`.

Two channels, because a routing table is not a statistic:

* the seven vector statistics come through the probe route (`-probe NLRIP5`, `capture mode
  "normal"` on every probe) and `op_cvov -vector_data`, one invocation per pattern;
* the forwarding tables come from the OT report that every `ip` module writes when
  `-"IP Routing Table Export/Import" 1` is passed, converted with `op_res_to_xml` and parsed
  offline by `netlab-validate parse-rtables`.

Re-deriving the numbers needs no VM:

    netlab-validate parse-export  --case rip-convergence --out <f> <the 60 seed-*.txt>
    netlab-validate parse-rtables --case rip-convergence --merge --out <f> <the 180 rtable-*.txt>

reproduces every line of the checked-in `opnet.ref`, so a parser fix re-applies to the old capture
for free. (The seed-* files must be the case's sixty and no others: `staging-pi/` also holds the
four seeds of the transcription slip, which belong to no current list. `netlab-validate run`
warns when the capture's seeds are not the case's, and a test checks it.)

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
  `InsertTime`, while our FIB updates the entry in place and keeps the original stamp.
  Re-measured on the current capture, seed 1415, the routers that hear about the break:

  | | reference, 95 s table | ours, 95 s reading | ours, 50 s reading |
  |---|---|---|---|
  | `r0` | 61.477 s | 17.158894420143998 | 17.158894420143998 |
  | `r3` | 61.005 s | 12.820814518005999 | 12.820814518005999 |
  | `r4` | 64.355 s | 17.116661432632998 | 17.116661432632998 |

  Theirs is the instant the news arrived; ours is byte-identical to its own pre-break value, which
  is the proof that ours is answering the other question. Both sides are self-consistent; the two
  numbers are not the same quantity, and running a t-test between them would be testing two
  definitions against each other rather than two simulators. Our side's numbers above come out of
  `netlab-validate run-stats rip-convergence --seed 1415`, which prints the runner's derived
  values - including this one, which the case deliberately does not compare.

  So the harness compares the poisoned **metrics** - all 20 of them, exact, and they agree - and leaves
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
