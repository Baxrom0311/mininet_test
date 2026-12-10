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
that theory asks for are between 0.4% and 2.8%, which is a real claim about every number; at 12
they would be half as tight again, and 60 would cost 2.5x the VM time for a 1.6x improvement that
no statistic here needs.

## 7. The bands, sized from theory before the capture

Every band was computed from the closed-form per-run spread **before a single reference number was
read**, and none was touched afterwards. The recipe:

> band = 5 x se(difference of the two 24-run means), from the closed-form per-run standard
> deviation, with the **variance doubled** on the three collision-coupled statistics.

Three parts, each with a reason:

* **The per-run spread is the Poisson one.** The window is 39062.5 packet times. The offered count
  is a Poisson count, so its relative standard deviation is `1/sqrt(G x 39062.5)`; the accepted
  count is a thinned Poisson count, so it is `1/sqrt(S x 39062.5)`; the loss ratio is a binomial
  proportion, `sqrt(p(1-p)/offered)`. A band tighter than this would reject the two generators for
  being random.
* **The variance is doubled on the loss ratio and the two accepted counts.** A collision destroys
  at least two packets at once, so the per-reception outcomes are not independent draws; pairing
  doubles the variance of the count of losses to first order. The control is not inflated: its
  value is exact by work conservation.
* **Five standard errors, not three.** The harness passes a comparison when a TOST at `alpha =
  0.05` clears the band, which needs the band to exceed the observed difference by about 1.7
  standard errors. At three standard errors a perfectly correct model would land *inconclusive*
  about one time in five, which with twelve statistics would mean two or three inconclusive
  verdicts per run from nothing but the test's own machinery.

| load | statistic | per-run rel. sd | se(difference) | 5 x se | band used |
|---|---|---|---|---|---|
| `G = 0.25` | offered (control) | 1.012% | 0.292% | 1.461% | **1.5%** |
| | loss ratio | 1.786% | 0.516% | 2.578% | **2.6%** |
| | accepted packets / bits | 1.834% | 0.529% | 2.647% | **2.7%** |
| `G = 0.5` | offered (control) | 0.716% | 0.207% | 1.033% | **1.0%** |
| | loss ratio | 0.777% | 0.224% | 1.122% | **1.2%** |
| | accepted packets / bits | 1.662% | 0.480% | 2.398% | **2.4%** |
| `G = 1` | offered (control) | 0.506% | 0.146% | 0.730% | **0.75%** |
| | loss ratio | 0.286% | 0.083% | 0.413% | **0.5%** |
| | accepted packets / bits | 1.929% | 0.557% | 2.784% | **2.8%** |

`se(difference) = per-run sd x sqrt(2/24)`, the two sides being independent 24-run samples with the
same per-run spread.

These bands are wide enough that a correct model passes and narrow enough to be worth stating, and
they are nowhere near wide enough to hide the defect the case was built to look for: E-V6's pattern
on this scenario would move the loss ratio at `G = 1` from 0.86 to about 0.13, which is 170 bands.
