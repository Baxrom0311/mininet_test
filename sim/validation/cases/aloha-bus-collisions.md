# Case notes: `aloha-bus-collisions`

The case is `sim/modules/validate/src/case_aloha_bus_collisions.cpp`; this file is the long form of
its justification. Nothing here is read by any program.

**Clean-room rule**, as everywhere under `sim/`: this note describes the reference simulator's
behaviour in our own words and quotes numbers we measured, with their provenance. It contains none
of its model files, project files or documentation text.

Why it exists, in one paragraph: `eth-coax-collisions` found a 6.5x disagreement in collision
behaviour on a loaded CSMA/CD segment (issue E-V6 in `sim/docs/ethernet.md`), and one case seeing a
defect is not the same as knowing where the defect is. A CSMA/CD station contains two mechanisms
that can each produce too few collisions: the *collision machinery* in the medium (two overlapping
transmissions must destroy each other) and the *deference machinery* in the MAC (a station must
start transmitting when its own backoff says so, not when the medium is conveniently quiet). This
case removes the second one entirely. Its stations have no receiver, so carrier sense is not
disabled but physically impossible, and they have no MAC at all. Whatever it finds is about the
medium.

## 1. Which ALOHA this is, and how that was established

It is **unslotted (pure) ALOHA**, and that was read off the behaviour rather than off any name -
nothing in either scenario is called ALOHA, and the word appears only in our case id.

Three properties, each checked rather than assumed:

* **No carrier sense is possible.** A station node in the reference scenario holds exactly two
  modules: a traffic source and a bus *transmitter*. There is no bus receiver and no receiver
  channel, so there is no object in the station that could report the state of the medium, and no
  MAC process between the source and the transmitter that could act on it. Our station is built
  the same way (`run_aloha_bus`: one `PoissonSource` processor, one transmitter, one tap that binds
  the transmitter and nothing else). A station therefore transmits at the instant its source hands
  it a packet, which is the defining property of ALOHA rather than CSMA.
* **No slotting is possible.** Nothing in either scenario emits a clock or a frame boundary: the
  source draws exponential interarrivals and transmits on arrival, so transmission instants are
  continuous. Slotted ALOHA would require a station to round its start up to a slot edge, and there
  is nothing in a station that could.
* **The vulnerability period is exactly two packet times.** Every tap sits at the same position and
  the bus link's per-metre delay is zero on both sides, so propagation is exactly zero and a
  reception at the monitor occupies the same interval as the transmission that caused it. A tagged
  packet is destroyed by any transmission that starts in the packet time before it or the packet
  time during it: 2T, with no `a` term and no guard interval. Two transmissions that are exactly
  contiguous do **not** collide, which was checked against the reference medium's own collision
  rule and matters only at measure zero here.

So loss ratio `1 - exp(-2G')` and useful throughput `S = G exp(-2G')`, with `G` the offered load in
packets per packet time. **Slotted** ALOHA would give `S = G exp(-G')` and `1 - exp(-G')` instead,
because a station that may only start on a slot edge is exposed for one packet time and not two;
the capture tells the two apart on its own, and by a margin no band here could absorb:

| load | slotted `1 - exp(-G')` | unslotted `1 - exp(-2G')` | the capture's 24-run mean (se) |
|---|---|---|---|
| `G = 0.25` | 0.219575 | 0.390937 | **0.390095** (0.001755) |
| `G = 0.5` | 0.390937 | 0.629042 | **0.629375** (0.000795) |
| `G = 1` | 0.629042 | 0.862390 | **0.863457** (0.000470) |

The captured loss ratio is `+0.22 %`, `-0.05 %` and `-0.12 %` from the unslotted form - 0.48, 0.42
and 2.27 standard errors of its own mean - and `-43.7 %`, `-37.9 %` and `-27.2 %` from the slotted
one, which is 97, 300 and 499 standard errors. The structural argument above and the capture agree,
and neither rests on the other.

The dash on `G'` is the one refinement that matters:

**`G' = G(N-1)/N`, not `G`.** A tagged packet cannot be destroyed by its own station: a station's
packets are serialised by its own transmitter, so the interfering load is the other `N-1` stations'
share. At `N = 120` that is a correction of `-0.42% / +0.65%`, `-0.83% / +0.49%` and `-1.65% /
+0.26%` on throughput / loss at the three load points - which is 2 to 6 standard errors of a
24-run mean, so it is not cosmetic.

**And the capture resolves it, at two of the three loads.** Measured against the 24-run standard
error of the reference mean, the self-exclusion form is the one the reference simulator agrees with
at the two lighter loads and the textbook `N -> infinity` form is not:

| load | statistic | distance from `G(N-1)/N` form | distance from `G` form |
|---|---|---|---|
| `G = 0.25` | loss ratio | **-0.48** se | -1.92 se |
| `G = 0.25` | accepted packets | **+0.91** se | +2.48 se |
| `G = 0.5` | loss ratio | **+0.42** se | -3.45 se |
| `G = 0.5` | accepted packets | **-0.93** se | +3.54 se |
| `G = 1` | loss ratio | +2.27 se | -2.57 se |
| `G = 1` | accepted packets | -2.56 se | +3.36 se |

At `G = 1` the capture sits *between* the two forms and so decides nothing between them; what it
does show there is a residual of `+0.0009` on the loss ratio and `-0.65 %` on the accepted count
against the self-exclusion form, 2.5 standard errors and about a quarter of the band. It is not
the self-exclusion factor - conditioning each run on **its own** measured offered count rather than
on the nominal one leaves the residual unchanged (`+0.00088`, t = 2.49; `-0.646 %`, t = -2.48) - so
it is the second of the two approximations the next paragraph declares, the one of order `G/N`,
which is 0.83 % at this load. It is recorded rather than removed: a closed form is shipped with
the error it has, and this one is inside every band it enters.

Two approximations are left and both are stated in `analytic.ref`: the offered process on the wire
is a superposition of renewal processes rather than a Poisson process (perturbed at order `G/N`,
which is why the case insists on 120 stations and refuses `G/N >= 0.05`), and a station whose
transmitter is busy delays its next packet instead of dropping it. Neither touches the control,
whose value follows from work conservation alone.

## 2. Three offered loads, one of them past the peak

`G = 0.25`, `0.5`, `1.0`, on three buses with no object in common, in one network model on each
side. The point of three is that `G exp(-2G)` is not monotone: it peaks at `G = 0.5`, and at `G =
1` the medium accepts **fewer** packets than at `G = 0.25` while carrying four times the offered
traffic. A model that collides too little cannot fake that shape - it would keep climbing. The
third point is where collisions dominate: 86% of receptions are destroyed.

| load | offered packets in the window | accepted | loss ratio | where on the curve |
|---|---|---|---|---|
| `G = 0.25` | 9765.625 | 5947.88 | 0.390937 | below the peak |
| `G = 0.5` | 19531.25 | 7245.27 | 0.629042 | at the peak |
| `G = 1` | 39062.5 | 5375.38 | 0.862390 | past it, collisions dominate |

Running all three in one network rather than as three cases is what `eth-coax-collisions` does, for
the same two reasons: one capture instead of three, and the three points share a seed, so a
reference-side oddity that affected one load point and not the others would show up as a
disagreement in shape rather than hiding in run-to-run noise.

## 3. Every parameter, and why it has that value

| parameter | value | why |
|---|---|---|
| `stations` | 120 | large enough that per-station utilisation is 0.21% to 0.83%, so the self-queueing correction is second order and the superposition is near-Poisson; small enough to run three of them in one model. The runner refuses `G/N >= 0.05`. |
| `data_rate_bps` | 1e6 | sets the packet time at 1.024 ms with the packet size below; nothing else depends on it. |
| `packet_bits` | 1024 | fixed-length packets are what the closed form is about. The reference generator's `Packet Format` is NONE, so the packet on the wire is unformatted and 1024 bits exactly - no MAC header anywhere, which the accepted-bits statistic pins. |
| `offered_load_g_a/b/c` | 0.25 / 0.5 / 1.0 | section 2. |
| `duration_s` | 45 | 40 s of window after the warm-up, which is 39062.5 packet times: enough that the Poisson counting noise on the offered load is 0.5% to 1% per run. |
| `warmup_s` | 5 | the sources start at `t = 0` on both sides and the medium is memoryless, so the only transient is the filling of 120 transmitter queues, which takes one packet time. 5 s is three orders of magnitude more than needed and costs 11% of the run. |

### The window edge

Not binding here, and that is by construction rather than by luck. The rule
(`sim/docs/validation.md`, section 6) is that `warmup_s` must not coincide with a periodic write
instant. Every source in this case draws an **exponential** interarrival, so no statistic has a
periodic write instant at all and the probability of a sample landing within the 1 ns reference
edge tolerance of `t = 5 s` is ~1e-6 per run per statistic. Nothing in the case depends on which
side of the edge such a sample fell.

## 4. The four statistics per load point, and what each one claims

All four are read off the monitor's receiver channel, `mon<k>.bus_rx0.channel [0]`. The module and
node names are the same on both sides, so our owner string and the reference's
`<subnet>.<node>.<module>.<submodule>` differ only by the subnet.

| statistic | reduction | what it is | closed form |
|---|---|---|---|
| `bus receiver.packet loss ratio` | `count` | **the control**: one sample per reception, accepted or not, so the number of samples is the number of packets the stations put on the medium | `G x W/T` |
| `bus receiver.packet loss ratio` | `mean` | the fraction of receptions destroyed | `1 - exp(-2G')` |
| `bus receiver.throughput (packets/sec)` | `sum` | accepted packets (the statistic is written only for an accepted reception) | `G exp(-2G') x W/T` |
| `bus receiver.throughput (bits/sec)` | `sum` | the same packets in bits, which pins the frame geometry | `1024 x` the above |

Every reduction is `sum`, `count` or `mean` because the capture is a **summary** export clipped to
the window: its columns are an element count, a sample mean and the extremes, and `header_value()`
refuses a rate from it - its columns describe a file and not a window. A rate is therefore compared
as the window's sum or count, which is the same claim divided by a window length both sides share.

The **control** is the first row and it is the reason the other three mean anything: it contains no
collision behaviour whatsoever, only the generators. If it agrees, the two scenarios are offered
the same traffic and the remaining three numbers are about the medium. If it did not agree, nothing
else in the case could be interpreted.

### How the four were identified, which was measured and not guessed

A four-station diagnostic scenario with sixteen candidate probes was run first, and the export said
which statistics exist, which carry samples, and what a sample means. Three findings decided the
table above:

* `bus receiver.packet loss ratio` is written **once per reception**: 1919 samples against 1953
  packets offered in the diagnostic's 4 s of generation, the difference being the packets still in
  flight at the end. That is what makes its element count the offered load.
* `bus receiver.throughput (packets/sec)` had **exactly twice** as many elements (3836) as the loss
  ratio had, with values in `{0, 1}` and a sum equal to the accepted count: it is written twice per
  reception, a zero and then the value. Its mean is therefore not a rate and its **sum** is the
  accepted count. Our side writes one sample of 1.0 per accepted reception, so the sums agree while
  the element counts never will - which is exactly why the reduction is `sum` and not `count`.
* `bus receiver.collision status` was **rejected**. It had 1181 elements against the loss ratio's
  1919 on the same run, so it is written on channel state changes rather than once per reception,
  and its mean is not the loss ratio. Our own `bus receiver.collision status` is written once per
  reception, so comparing the two would have compared two different quantities and, at these loads,
  would have produced a plausible-looking disagreement out of nothing.

### What is deliberately NOT compared, and why

The **bus link's** own `bus.throughput (packets/sec)` and `(bits/sec)`. They are probed on the
reference side as a cross-check and are not in the case, because the two sides define them
differently and the difference is a real one:

* on the reference side the link statistic's series was **sample-for-sample identical** to the
  monitor receiver's - same element count, same mean, same variance, at all three loads - so the
  link statistic counts *accepted receptions*, the union over the bus's receivers.
* our bus link records it at the **end of each transmission**, accepted or not, which on a lossy
  medium is a different quantity: at `G = 1` it would read 7.3 times larger.

That is a netmodel defect rather than a choice, and it is written up as **E-V9** in
`sim/docs/ethernet.md`. It is kept out of this case so that one defect is not tested twice: the
case is about collisions, and E-V9 is about where a statistic is written.

The stations' own `bus transmitter.*` statistics are not compared either: there are 360 of them,
they are local statistics (one probe per station), and they say nothing the control does not.

## 5. The reference side

### The scenario

Built by a program, not drawn: an external-model-access generator writes every model file and the
scenario is never opened in a GUI. The generator, the capture script and the call-level recipe live
outside this repository in the reference-tooling tree (`nlaloha.em.c`,
`capture-aloha-bus-collisions.sh`). What it builds:

* a **station node model** per load point: a source module wired on stream 0 to a bus transmitter
  with one channel at the case's data rate. The source is the installed single-stream generator,
  configured with an exponential interarrival of `N x T / G` seconds, a constant packet size of
  1024 **bits**, packet format NONE (so the packet is unformatted and carries no header), start
  time 0 and no stop time. Three variants, one per load, differing only in the interarrival.
* a **monitor node model**: a bus receiver with one channel wired to a sink process. The sink is a
  repaired copy of the installed one - the installed sink has two simultaneously true transitions
  out of its discard state and aborts on the first packet it receives, which is a trap already
  recorded for the other bus cases.
* a **network model** holding three bus links, each with a zero per-metre delay and a zero bit
  error rate, 120 station nodes and one monitor node tapped onto it. A station's tap binds its
  transmitter and leaves the receiver field empty; the monitor's tap binds its receiver and leaves
  the transmitter field empty. That asymmetry is the whole scenario: it is what makes the stations
  deaf and the monitor mute.
* a **probe list**: three statistic probes per load point for the three compared statistics, plus
  two link probes per load point as the cross-check of section 4.

### A measured trap worth recording

The first four versions of the generator produced a scenario that ran and generated **no traffic at
all** - one event per processor, every statistic empty, and not one diagnostic anywhere. The node
model read back correctly: the right process model, the begin-simulation interrupt enabled, the
generator's five attributes stored with the right values. The simulation simply created each
process and never interrupted it.

What fixed it was giving the hand-built node model the same *shape* an installed one has, in five
respects at once: `Stop Time` set explicitly as well as `Start Time`; all five of the generator's
attributes **declared** on the module before any of them is given a value; the transceiver
channel's packet-format list set explicitly instead of left to its default; the stream's interrupt
method and path set explicitly; and the node model's own model-level attributes (comments, keywords
and icon) set. The five were applied together and which one was decisive was not isolated, because
the next thing needed was a capture and not a bisection. The lesson for the next hand-built node
model is the general one: an EMA-written model that is *readable* is not necessarily *runnable*, and
the symptom of the difference is silence rather than an error.

An earlier version put the generator's parameters in the node model's `attribute assignments` list.
That list is accepted without a word and **discarded**: a readback showed it gone and the run used
the process model's own defaults. Module attributes belong on the module object.

### The capture

24 runs of 45 s, one batch, one summary export per run clipped to `[5 s, 45 s]`:

```
op_runsim -net_name NLAL-aloha3 -duration 45 -seed <s> -kernel_type optimized
          -ov_file <tag> -log_file <tag> -noprompt -probe NLAL-aloha3
op_cvov -m <tag> -vector_header -vector_header_format HOSF#tT-vsmM
        -output_file_path <share>\<tag>.txt -time_precision 17 -data_precision 17
        -vector_min_time 5 -vector_max_time 45
```

One conversion per seed, not one per statistic: a `-vector_header` export needs no
`-vector_patterns` and dumps every recorded statistic as one row. The whole seed list goes into a
single batch because the reference simulator runs in a VM that is a single-threaded resource shared
with other agents, and 72 queue slots for one capture would be antisocial. Each run costs 0.06 s of
VM time and about 400 000 events.

The staging files carry the provenance header the repository's own `fetch_reference.sh` writes, so
`netlab-validate parse-export` reads them unchanged and `opnet.ref` records the command, the
window, the net name and one sample per seed.

## 6. The seed list, and why it is not a ladder

24 seeds: **the first 24 four-digit blocks of the decimal expansion of e**, in order.

```
7182 8182 8459 452 3536 287 4713 5266 2497 7572 4709 3699
9595 7496 6967 6277 2407 6630 3535 4759 4571 3821 7852 5166
```

An arithmetic ladder would have been wrong here, and measurably so. `sim/docs/validation.md` 12.1
measured that the reference simulator's first random draw of a run is an **affine function of the
seed**, so an arithmetic seed list sweeps a rank-1 lattice through the draw instead of sampling it,
the per-seed numbers are not independent replications, and every t-test and TOST computed from them
is nominal only - in the direction of too eager, because a sweep of part of the support understates
the spread. This is a contention case in which *every* compared number has real spread, so that
bias would land on all twelve.

The list is fixed in the case definition and in the capture script, was written down before any
number was looked at, and passes both of the checks `rip-convergence` uses:

* longest run of equal successive differences: **1** (the limit is 4),
* largest order-statistic gap: **0.21** of the support (the limit is 0.30),
* and, as a third reading, Spearman's rank correlation between value and position in the list:
  **-0.04**.

Because it is not arithmetic, the case needs no `seeds_arithmetic_ok` waiver.

24 rather than 12 or 60 is the band arithmetic of section 7 run backwards: at 24 seeds the bands
the measured spreads ask for are between **0.34% and 2.72%**, which is a real claim about every
number; at 12 they would be half as tight again, and 60 would cost 2.5x the VM time for a 1.6x
improvement that no statistic here needs.

## 7. The bands, each one re-derived from the measured spread

A band in this case is not a round number and not a judgement about which quantity matters. Every
one of the twelve is **computed from the per-run spread of that statistic on both sides**, by one
rule applied mechanically:

> band = 5 x se(difference of the two 24-run means) / |reference mean|,
> se(difference) = sqrt(sd_reference^2 + sd_ours^2) / sqrt(24)

This is the rule `eth-coax-collisions` uses, with 5 standard errors in place of its 3 for the
reason in the third bullet below. Nothing in it looks at the *difference* of the two means, so the
bands are fixed before any verdict exists; what follows is the arithmetic, with its inputs.

| load | statistic | sd reference | sd ours | se(difference) | 5 x se | **band** | theory-only band it replaces |
|---|---|---|---|---|---|---|---|
| `G = 0.25` | offered (control) | 1.1460 % | 0.9137 % | 0.2992 % | 1.4959 % | **1.50 %** | 1.5 % |
| | loss ratio | 2.2040 % | 1.4976 % | 0.5439 % | 2.7196 % | **2.72 %** | 2.6 % |
| | accepted packets / bits | 1.2983 % | 1.0608 % | 0.3422 % | 1.7112 % | **1.72 %** | 2.7 % |
| `G = 0.5` | offered (control) | 0.6452 % | 0.6335 % | 0.1846 % | 0.9228 % | **0.93 %** | 1.0 % |
| | loss ratio | 0.6191 % | 0.7918 % | 0.2052 % | 1.0259 % | **1.03 %** | 1.2 % |
| | accepted packets / bits | 0.9124 % | 1.0480 % | 0.2836 % | 1.4182 % | **1.42 %** | 2.4 % |
| `G = 1` | offered (control) | 0.5792 % | 0.4003 % | 0.1437 % | 0.7186 % | **0.72 %** | 0.75 % |
| | loss ratio | 0.2667 % | 0.1918 % | 0.0671 % | 0.3353 % | **0.34 %** | 0.5 % |
| | accepted packets / bits | 1.3786 % | 1.0783 % | 0.3573 % | 1.7863 % | **1.79 %** | 2.8 % |

Every band is the rule's own value rounded **up** to two decimal places, so no declared band is
ever below the measurement that produced it. Re-run against the shipped bands the twelve read
`|difference| / se(difference)` between 0.025 and 0.956 and every TOST clears with `p <= 1e-4`;
the per-run spreads are bit-identical between runs, as they have to be for a deterministic model on
a fixed seed list, so the rule is self-consistent rather than re-fitted each time. The accepted packets and the accepted bits are one
series scaled by 1024, so they have one relative spread and one band.

**Ten of the twelve are tighter than before, one is unchanged, and one is wider.** The case first
shipped with bands sized from the closed-form per-run spread alone, before a reference number
existed - the Poisson/binomial sizing of the next subsection. The capture, and our own 24 runs,
then said what the spreads actually are:

* the **accepted counts** are much less variable than the sizing assumed, at all three loads
  (1.30 / 0.91 / 1.38 % on the reference side against 1.83 / 1.66 / 1.93 % predicted). The
  variance-doubling argument - a collision destroys two packets at once, so the per-reception
  outcomes are paired - overstates the effect on the *accepted* count, which is why those three
  bands tighten by 1.6x, 1.7x and 1.6x;
* the **loss ratio at `G = 0.25`** goes the other way: its reference-side spread is **2.204 %**
  where the same model predicted 1.786 %, so the rule asks for 2.72 % and the band is **widened
  from 2.60 %**. That is the one widening in this case and it is written down because it is a
  widening: it is 4.6 %, it is forced by a measurement rather than chosen, and the comparison it
  governs sits 0.025 standard errors from zero either way, so no verdict in the case turns on it.

### The theory-only sizing the measurement replaced, and why it is kept

It is kept because it was written and committed before the capture, and because the comparison
between it and the measurement is the interesting part. The recipe was: 5 x se(difference) from the
closed-form per-run standard deviation, with the variance doubled on the three collision-coupled
statistics.

* **The per-run spread is the Poisson one.** The window is 39062.5 packet times. The offered count
  is a Poisson count, so its relative standard deviation is `1/sqrt(G x 39062.5)`; the accepted
  count is a thinned Poisson count, so it is `1/sqrt(S x 39062.5)`; the loss ratio is a binomial
  proportion, `sqrt(p(1-p)/offered)`. A band tighter than this would reject the two generators for
  being random. **Measured against it**: the offered-count spread came out at 1.146 / 0.645 /
  0.579 % against 1.012 / 0.716 / 0.506 % predicted, each within 1.0 standard error of the sd
  estimate itself (`sd/sqrt(2(n-1))`, which is 0.15 / 0.11 / 0.08 % at n = 24). The generators on
  both sides are Poisson, as the control claims.
* **The variance is doubled on the loss ratio and the two accepted counts.** A collision destroys
  at least two packets at once, so the per-reception outcomes are not independent draws; pairing
  doubles the variance of the count of losses to first order. **Measured against it**: it is about
  right for the loss ratio at the two heavier loads (0.619 and 0.267 % against 0.776 and 0.286 %
  predicted) and wrong in both directions elsewhere - too small at `G = 0.25` and too large on
  every accepted count. The first-order pairing argument is not a usable predictor here, which is
  the reason the shipped bands are measured and not derived.
* **Five standard errors, not three.** The harness passes a comparison when a TOST at `alpha =
  0.05` clears the band, which needs the band to exceed the observed difference by about 1.7
  standard errors. At three standard errors a perfectly correct model would land *inconclusive*
  about one time in five, which with twelve statistics would mean two or three inconclusive
  verdicts per run from nothing but the test's own machinery. **Measured**: the largest
  |difference| of the twelve is 0.956 standard errors, so five leaves a factor of 2.4 of headroom
  on the 1.7 the test needs, and every one of the twelve TOSTs clears its band with `p < 1e-4`.

`tests/test_case_aloha_bus_collisions.cpp` re-derives a bound for every band from the captured
sample alone - `5 x sd_reference / (|mean| sqrt(24))` is a true lower bound on five standard errors
of the difference whatever our spread is - so no band can later be widened or quietly rounded
without the test saying so. The upper bound it checks, 10 standard errors of the reference mean, is
where `5 x sqrt(1 + (sd_ours/sd_reference)^2)` sits for these twelve (6.05 to 8.12) plus room for
our spread to move.

These bands are narrow enough to be worth stating and nowhere near wide enough to hide the defect
the case was built to look for: E-V6's pattern on this scenario would move the loss ratio at
`G = 1` from 0.86 to about 0.13, which is **248 bands**.

## 8. The verdict: three sides, twelve numbers, and they all agree

`netlab-validate run aloha-bus-collisions`, 24 paired seeds a side, window `[5, 45)` s:

```
summary: 12 pass, 0 fail, 0 inconclusive, 0 without reference, 0 error
```

The comparison the harness takes is **ours against the capture**; the closed form is the third
column, and is also checked on its own - `tests/test_cases.cpp` recomputes all twelve from the
case's own parameters, and a run against a reference tree holding only `analytic.ref` reports the
same `12 pass, 0 fail`. All three sides in one table, with the per-run relative standard deviation
of each sample beside its mean:

| load | statistic | closed form | reference (sd) | ref vs cf | ours (sd) | ours vs cf | **ours vs ref** | band |
|---|---|---|---|---|---|---|---|---|
| `G = 0.25` | offered (control) | 9765.625 | 9778.42 (1.146 %) | +0.131 % | 9759.62 (0.914 %) | -0.061 % | **-0.192 %** | 1.50 % |
| | loss ratio | 0.390937 | 0.390095 (2.204 %) | -0.215 % | 0.390041 (1.498 %) | -0.229 % | **-0.014 %** | 2.72 % |
| | accepted packets | 5947.88 | 5962.30 (1.298 %) | +0.242 % | 5952.79 (1.061 %) | +0.083 % | **-0.160 %** | 1.72 % |
| | accepted bits | 6090631.4 | 6105400.2 (1.298 %) | +0.242 % | 6095658.7 (1.061 %) | +0.083 % | **-0.160 %** | 1.72 % |
| `G = 0.5` | offered (control) | 19531.25 | 19517.75 (0.645 %) | -0.069 % | 19544.79 (0.634 %) | +0.069 % | **+0.139 %** | 0.93 % |
| | loss ratio | 0.629042 | 0.629375 (0.619 %) | +0.053 % | 0.629089 (0.792 %) | +0.007 % | **-0.045 %** | 1.03 % |
| | accepted packets | 7245.27 | 7232.81 (0.912 %) | -0.172 % | 7249.00 (1.048 %) | +0.051 % | **+0.224 %** | 1.42 % |
| | accepted bits | 7419158.2 | 7406397.8 (0.912 %) | -0.172 % | 7422976.0 (1.048 %) | +0.051 % | **+0.224 %** | 1.42 % |
| `G = 1` | offered (control) | 39062.5 | 39091.00 (0.579 %) | +0.073 % | 39050.13 (0.400 %) | -0.032 % | **-0.105 %** | 0.72 % |
| | loss ratio | 0.862390 | 0.863457 (0.267 %) | +0.124 % | 0.862909 (0.192 %) | +0.060 % | **-0.064 %** | 0.34 % |
| | accepted packets | 5375.38 | 5336.94 (1.379 %) | -0.715 % | 5353.50 (1.078 %) | -0.407 % | **+0.310 %** | 1.79 % |
| | accepted bits | 5504390.9 | 5465029.9 (1.379 %) | -0.715 % | 5481984.0 (1.078 %) | -0.407 % | **+0.310 %** | 1.79 % |

Three things in that table, in order of how much they are worth:

* **The two simulators agree to 0.31 % on every number**, worst case, and the worst case is an
  accepted count at the load where collisions destroy 86 % of the traffic. The largest |difference|
  of the twelve is **0.956 standard errors** of the difference and the smallest is 0.025; every
  TOST clears its band with `p < 1.4e-4`, and the difference tests give `p` between 0.46 and 0.98,
  which is what two samples of one quantity look like.
* **Both simulators agree with the closed form**, to 0.72 % on their side and 0.41 % on ours. The
  largest closed-form residual on either side is the accepted count at `G = 1`, and section 1 shows
  it to be the declared order-`G/N` approximation of the ALOHA formula rather than a property of
  either model: it survives conditioning on each run's own offered count, and it is the same sign
  on both sides - `-0.72 %` on theirs against `-0.41 %` on ours.
* **The control agrees first.** The offered packet count carries no collision behaviour at all - it
  is the two generators and the work conservation of two transmitters - and it agrees to 0.19 %,
  0.14 % and 0.11 %. Without that the other nine numbers would be uninterpretable; with it, they
  are about the medium.

### The shape, which is the part a single operating point cannot give

`G exp(-2G)` peaks at `G = 0.5` and falls after it, so the accepted count has to **go down** from
`G = 0.5` to `G = 1` while the offered load doubles. It does, on all three sides:

| | `G = 0.25` | `G = 0.5` | `G = 1` |
|---|---|---|---|
| offered (cf / ref / ours) | 9765.6 / 9778.4 / 9759.6 | 19531.3 / 19517.8 / 19544.8 | 39062.5 / 39091.0 / 39050.1 |
| accepted (cf / ref / ours) | 5947.9 / 5962.3 / 5952.8 | 7245.3 / 7232.8 / 7249.0 | 5375.4 / 5336.9 / 5353.5 |
| accepted, as a fraction of the peak | 0.821 / 0.824 / 0.821 | 1 / 1 / 1 | 0.742 / 0.738 / 0.739 |

The third row is the test a model that collides too little cannot pass: it would keep climbing past
the peak instead of coming back down to 0.74 of it. Ours comes back to **0.739** where the
reference comes back to **0.738** and the closed form says 0.742.

## 9. Does the E-V6 shortfall appear here? No - and that is the case's main result

`eth-coax-collisions` found that our stations collide **6.5 times less often** than the reference's
at the same offered load on a loaded CSMA/CD segment (issue **E-V6**, `sim/docs/ethernet.md`). This
case was built to find out whether that defect is in the *medium* - where two overlapping
transmissions must destroy each other - or in the *MAC*, where a station must start transmitting
when its own backoff says so rather than when the medium is conveniently quiet. Its stations have
no receiver and no MAC at all, so only the medium is left.

**The medium is right.** The directly comparable quantity is the fraction of receptions destroyed,
which on both sides is a count of collision victims divided by an offered count:

| offered load | reference | ours | **ours / reference** |
|---|---|---|---|
| `G = 0.25` | 0.390095 destroyed/offered | 0.390041 | **0.99986** |
| `G = 0.5` | 0.629375 | 0.629089 | **0.99955** |
| `G = 1` | 0.863457 | 0.862909 | **0.99936** |
| *(for comparison)* 29.7 % of a coax channel | 0.1469 collisions/frame | 0.0222 | **0.149** |
| *(for comparison)* 69.2 % of a coax channel | 1.0822 collisions/frame | 0.1678 | **0.155** |

In absolute counts at the heaviest load: **33748** destroyed receptions per run on the reference
side against **33702** on ours, a difference of 0.13 %. E-V6's factor would have made ours about
5200.

So the two cases are not two readings of one defect. What this case exercises and finds correct:

* two transmissions that overlap on a bus destroy each other, and a reception with any overlap is
  rejected (`bus_coll` and `bus_ecc` in `sim/modules/netmodel/src/pipeline.cpp`);
* the vulnerability period is exactly two packet times, which is what the three loss ratios
  measure - a one-packet-time window would read the slotted form, 27 % to 44 % lower, which
  section 1 shows the capture excludes at 97 to 499 standard errors;
* the geometry does not matter to it, and this is the sharpest part. In E-V6's isolation table the
  row "**the three taps at the SAME place (zero propagation)**" reads **zero collisions**. Every tap
  in this case is at the same place, and it reads the full ALOHA collision rate at all three loads.
  The geometry that suppresses every collision when a deference process is in the path suppresses
  none when it is not.

**E-V6 is therefore confined to the deference machinery**, which is where the independent audit of
`eth-coax-collisions` placed it on the evidence of two focused measurements: a deference timer
expiring at the same instant a carrier arrives loses the event-key tie, so our station defers where
the reference's commits and collides. This case is a third, independent reading of that conclusion
reached from the other direction - take the deference process out of the path and the disagreement
goes with it. It says the fix belongs in `eth_defer_v2` / `EthernetMac`, that nothing in the medium
needs to change, and it is now the evidence for the second half of that.

The negative statement deserves to be made as plainly as the positive one: **this case does not
reproduce E-V6, and it would have if the defect were wider than deference.** Its bands are between
0.34 % and 2.72 %, and E-V6's pattern on this scenario would move the loss ratio at `G = 1` by
**248 bands**.

## 10. Issue E-V9, and why no comparison here is affected by it

While the four statistics were being identified, the bus **link's** own `bus.throughput
(packets/sec)` and `(bits/sec)` turned out to mean different things on the two sides. On the
reference side the link series was sample-for-sample identical to the monitor receiver's, so it
counts *accepted receptions*; ours is recorded in `Network::Impl::tx_end` at the end of every
transmission, accepted or not. On this medium that is a factor of **1.64, 2.70 and 7.27** at the
three loads. It is written up as **E-V9** in `sim/docs/ethernet.md` and is **open and unfixed**: the
fix belongs to the netmodel module, not to this case and not to the ethernet module.

**No comparison in this case runs through the link.** All twelve numbers are read off the monitor's
receiver channel, where the two definitions coincide: our receiver writes the loss sample once per
reception and the throughput sample only for an accepted one, which is the reference's behaviour
and is what section 4 identified. That is a property of the case definition rather than a remark -
`tests/test_case_aloha_bus_collisions.cpp` checks that each of the twelve `StatTarget`s owns a
`.bus_rx0.channel [0]` statistic, so a later edit cannot quietly route one through the link.

The same test file holds the measurement behind E-V9, as a three-station arithmetic scenario in
which exactly one transmission in three is accepted by construction: the link reads 750 where the
monitor's receiver reads 250, and the link's own *loss ratio* - mirrored from the receiver once per
reception - reads 2/3 correctly. That asymmetry inside one link object is the whole of the issue.
The test pins the current behaviour, so the issue cannot be closed by accident, and it will fail
the day the fix lands, which is when it should be closed by hand together with this note.

## 11. Cost

| | |
|---|---|
| reference side | 24 runs x 45 s in one batch; 0.06 s of VM time and about 400 000 events each |
| our side | 24 runs x 45 s over three buses of 120 transmit-only stations: **193 s** for the whole case, measured 2026-12-10 with a dozen other agents' builds and validation runs on the machine |
| what the case holds | 12 comparisons, 12 closed forms, 2 reference files, 24 seeds, 1 test file |

The 193 s is the figure the `netlab_validate_suite` budget in
`sim/modules/validate/CMakeLists.txt` is sized against. It moves with the other agents' load on the
machine by a factor of about 1.5 either way.
