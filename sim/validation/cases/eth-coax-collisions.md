# Case notes: `eth-coax-collisions`

The case itself is **data in code** (`sim/modules/validate/src/case_eth_coax_collisions.cpp`,
its own translation unit so that `cases.cpp` carries one line of it); this file is the long form
of its justification, the recipe for the reference side, and the write-up of what the comparison
found.

Its sibling `eth-coax-bus-csmacd` is the collision-FREE coaxial case and is a regression gate:
every number in it is exact and the two simulators agree bit for bit. This case is the opposite
in every respect, deliberately.

## 1. What the case is, and why nothing in it is exact

Two independent 10Base2 coaxial segments in one model, six stations each, assembled by
`ethernet::EthBuilder` out of the same process models as the sibling case - the bus MAC
(`ethernet_mac_v2` in its bus mode), the deference process (`eth_defer_v2`), the bus transceivers
(`eth_bus_tx` / `eth_bus_rx`) and the shared medium (`eth_bus_medium`), with a `simple_source`, an
`ethernet_mac_interface` and an `eth_sink_v2` above each MAC.

Each station offers a **Poisson** stream of 1000-byte payloads to its right-hand neighbour (the
last one to its left-hand neighbour, so every frame travels exactly one tap spacing), and all six
start at the same instant. The segment is therefore **contended**: a frame that arrives while the
medium is busy defers, two frames that defer to the same transmission are released together, and
from there the collision, the 32-bit jam, the truncated binary exponential backoff and the
16-attempt retransmission limit all fire.

**No per-seed number of ours can agree with the reference simulator's, and the case says so in its
own description.** The backoff draws random numbers; our random streams are ours and theirs are
theirs, so seed 1 on our side and seed 1 on theirs are two different realisations of the same
stochastic process. What is comparable is the *distribution* of a per-run number over independent
replications, which is what this harness compares and why it refuses a single replication
(`sim/docs/validation.md` section 1). Everything below is therefore an aggregate over 20 seeds,
and every equivalence band is sized from the measured spread of the two samples.

Runner: `eth-coax-collisions` in `sim/modules/validate/src/case_eth_coax_collisions.cpp`
(registered with one line in `src/runner.cpp`).

## 2. Two operating points in one case, and why that is the honest shape

`sim/docs/validation.md` section 11 records that "a case is one scenario at one operating point"
and that a curve needs several cases. This case does carry two operating points, and it does it
without bending that rule: it is still **one** scenario - one network, one run per seed - that
happens to contain two media that share nothing. The alternative, two cases, would have meant two
scenarios, two reference files and two runs per seed on each side, and the two points would have
come from different runs with different realisations.

As built, the light and the loaded segment are measured **in the same run, from the same seed**,
so the statement "collisions rise by a factor of X between 30 % and 69 % offered load" is a
*paired* comparison with no run-to-run variation in it at all. `tests/test_case_eth_coax_collisions.cpp`
checks exactly that, per seed, on the captured reference data.

The two media interact only through the two things they share - the simulation clock and the
model's object numbering - and neither can carry traffic. In the reference scenario they are
500 m apart in the metre grid of the subnet; in ours they are two `eth_bus_medium` modules with no
stream between them, which is also why this is the first shared-medium case in the catalogue that
occupies **two** partitions instead of one.

## 3. Every parameter, and why it has that value

| parameter | value | why |
|---|---|---|
| `stations` | 6 per segment | enough that two or three stations regularly defer to the same transmission, which is where contention actually comes from; small enough that one run of ours costs ~40 s. |
| `data_rate_bps` | 1e7 | 10Base2 is a 10 Mbit/s medium and the coax MAC has no other rate. Same as the sibling case. |
| `tap_delay_s` | 1.5e-7 | 30 m of coaxial cable at 5 ns/m (0.65 c), the same per-metre delay as the sibling case. Six taps span 150 m, inside the 185 m a 10Base2 segment allows (the sibling case's 50 m spacing would have given 250 m with six stations, which is not a legal segment). |
| `payload_bits` | 8000 | 1000 bytes: well above the 512-bit minimum frame so no padding is involved, and large enough that one frame is 820.8 us, which keeps the number of frames - and therefore the cost of a run on our side - down at a given utilisation. The reference generator's `Packet Size` attribute is in BYTES, so the generator program is given the payload in bits and divides by 8 itself (the trap the sibling case documents). |
| `interval_a_s` | 0.0168 | the light point. Six stations at a mean interarrival of 16.8 ms offer 6 x 820.8 us / 16.8 ms = **29.31 %** of the channel in frames, or **29.66 %** counting the 9.6 us interframe gap. |
| `interval_b_s` | 0.0072 | the loaded point: 6 x 820.8 us / 7.2 ms = **68.4 %** in frames, **69.2 %** with the gap. Both intervals are short exact decimals on purpose, so the identical value can be handed to the reference-side generator verbatim. |
| `start_s` | 0.1 | every station starts at the same instant. The sibling case staggers the starts by `interval/stations` precisely to make collisions impossible; here they are the subject, and with exponential interarrivals the phases decorrelate by themselves within a few frames. |
| `probe_station` | 2 | an interior station of each segment: it has neighbours on both sides, it both sends (to station 3) and receives (from station 1), and it is not an end tap. The reference scenario instruments the same station of each segment and nothing else - `capture mode "normal"` keeps every sample, and probing all twelve stations would multiply the result container by six for numbers the case does not compare. |
| `duration_s` / `warmup_s` | 30 / 5 | the measurement window [5, 30) s holds about 8 900 frames on the light segment and 20 800 on the loaded one - `stations x window / interval`, and the capture agrees (seed 1's probed station offers 1478 and 3455 of them). (An earlier version of this row said 12 500 and 29 200, which is seven stations over 30 s instead of six over 25; corrected by the audit.) The warm-up is sized from a measurement rather than from a habit: the reference's own window-clipped sub-window means over 60 s runs of this scenario are stationary from the start to within the per-window spread, at both operating points, and the queue at the loaded point settles within about a second. (The first version of that measurement was taken at a 250-byte payload by mistake; the audit re-took it at this case's own 1000-byte geometry over two seeds and the conclusion held - **section 10.3** has both.) The duration is a compromise with the cost of the suite: one run of ours is about 40 s and the case runs 20 of them (section 9). |
| `seeds` | 1, 4001, 8001, ..., 76001 | twenty widely separated seeds, **fixed before any number of either side was looked at**, the same list on both sides so the replications are paired. Twenty because every quantity here is random on both sides and the bands are divided by sqrt(20); separated rather than consecutive for the reason the sibling case records (`sim/docs/validation.md` section 12, "Are consecutive seeds independent replications?"). |
| `partitions` / `threads` | 2 / 2 | the medium and its taps of ONE segment must share a partition, but the two segments exchange no events, so this model really is cut in two. `netlab-validate determinism` reports two effective partition counts here where every other shared-medium case reports one. |

### The window edge

`sim/docs/validation.md` step 4 of "adding a case" says a window edge must not coincide with a
source write instant, because a few picoseconds of the reference converter's own clock drift then
decide a whole sample. That rule is about a **periodic** source, and it does not bind here: the
offered process is Poisson, so no write instant is special and the probability that any of them
falls within half a picosecond of 5 s or 30 s is of order 1e-8 per seed. The rule is quoted rather
than silently skipped because skipping it is normally wrong.

## 4. The ten statistics, and what each one can and cannot claim

Five per segment, on the probed station's MAC. Every reduction is `sum` or `mean`, and that is a
property of the **capture route**, not a preference: these numbers come from a summary export of
the reference simulator (section 5), whose columns are a count, a sample mean and the extremes, so
`header_value()` refuses `sum-per-time`, `count-per-time` and `time-average` from one. A rate is
therefore compared as the window's `sum`, which is the same claim divided by a window length both
sides share.

| statistic | reduction | what it is | analytic reference |
|---|---|---|---|
| `Ethcoax.Load (bits/sec)` | sum | the payload the MAC was handed in the window | **yes**: `payload x window / interval`, the expectation of a Poisson count times the payload |
| `Ethcoax.Traffic Received (bits/sec)` | sum | the payload the MAC decapsulated, i.e. what its left-hand neighbour delivered | no |
| `Ethcoax.Collision Count` | sum | the number of collisions the station took part in | no |
| `Ethcoax.Transmission Attempts` | mean | attempts per frame whose transmission finished | no |
| `Ethcoax.Delay (sec)` | mean | queueing + deference + every failed attempt + transmission + one tap-to-tap propagation | no |

**The offered load is the control, and it is the only closed form in the case.** It says that the
two simulators' generators really do offer the same Poisson traffic; without it, a difference in
any of the other four could be a difference in the traffic rather than in CSMA/CD. It is a count
of a Poisson process, so its own relative spread is 1/sqrt(n) - about 1.8 % per seed on the light
segment - and its band is sized from that and not from a hope of exactness.

**Four of the five have no closed form and none is invented for them.** 1-persistent CSMA/CD with
a Poisson offered process has no exact solution for the collision rate, the attempts per frame or
the delay, and the textbook figures (`1/(1 + 5a)` for the channel efficiency, `1/(1 + 2ae)`) are
approximations to the saturation throughput and not to any of these quantities. This harness does
not present a bound as a reference (`sim/docs/validation.md` section 3), so those four are compared
against the reference simulator alone. What *is* checked arithmetically in
`tests/test_case_eth_coax_collisions.cpp` is their invariants: the delay can never be below
`frame_time + one tap spacing`, the attempts per frame can never be below 1, and all three must be
larger on the loaded segment than on the light one in the same run.

### What is deliberately NOT compared, and why

* **`(global) Ethcoax.Delay (sec)`**, the one statistic the coax MAC registers globally and the one
  the sibling case compares. With two segments in one network it is the union of both segments'
  frames, so its mean is a frame-count-weighted average of two different operating points - a
  number with no physical meaning that would move if either segment's frame rate moved. The
  per-station **local** `Ethcoax.Delay (sec)` is compared instead; the reference registers it
  locally as well, and the capture reaches it through the probe route exactly like the other three.
* **The carried load as a fraction of the offered load.** Both are in the case, but the ratio is
  not: they are measured at two different stations (the probed station's offered load is its own,
  its carried load is its neighbour's), so the ratio carries the difference of two independent
  Poisson counts and is a much noisier quantity than either.
* **The bus link's own `bus.utilization` and `bus.throughput (bits/sec)`.** These exist on the
  reference side as *link* statistics and would be the most direct measure of the carried load, but
  reaching them needs a link-statistic probe object, which this project has never generated. The
  per-station `Traffic Received` was used instead; the link statistic is the better number and is
  left as named future work rather than guessed at.
* **The deference time** (`Ethcoax.Deference Time (sec)`), which both sides register. It would be
  the most direct measure of the contention this case is about, and it was left out only to keep
  the capture to five statistics per segment; it is the first statistic to add.

## 5. The reference side

### The scenario

Built by a program, never in the GUI: `NLCOLgen.em.c` under `~/netlab-oracles/opnet/ema/` (outside
this repository, with the reference tooling) writes `NLCOL-load2.nt.m` and `NLCOL-load2.pb.m`
straight into the simulator's model directory. Everything the generator does is listed in the
case's `opnet_note` and in `sim/docs/validation.md` section 13; the invocation is

    NLCOLgen.dev32.i0.em.x NLCOL-load2 5e-9 30 6 0.0168 0.0072 8000 0.1 2

(base name, bus delay s/m, tap spacing m, stations, interarrival A, interarrival B, **payload
bits**, start s, probed station index). Every file it writes starts with the prefix `NLCOL`,
because the VM is shared by several agents and the model directory is the only directory the
simulator searches.

It is a sibling of the collision-free case's `nlcoax.em.c` and differs from it in exactly four
ways, each of which is the point of this case: two bus links instead of one (500 m apart in the
subnet's metre grid), an **exponential** interarrival instead of a constant one, a different
interarrival per segment, and the same start time for every station instead of a stagger.

Two things on the reference side are inherited from the sibling case and are not this case's work:
the repaired `nl_sink` / `nl_ethcoax_station` copies (issue E-V4 - the installed `sink` process
model is damaged and aborts any run containing one), and the byte-valued `Packet Size`.

### The addressing, which was a real risk and was checked rather than assumed

The station model auto-assigns its MAC address through a **network-wide** rendezvous, not a
per-segment one, so with twelve MACs in one network the second segment's stations do not get the
addresses 0..5 and a destination computed within the segment would point at the other medium - a
mistake that produces a scenario that runs and delivers nothing. The generator assumes the k-th
MAC created gets address k and gives segment s the block `[6s, 6s+6)`. That assumption is checked
by measurement: a wrong block makes the probed station's `Ethcoax.Traffic Received (bits/sec)` a
statistic the run never writes, which `build_reference` refuses by name. Measured on the first run:
the probed station of **each** segment receives its neighbour's full offered load, so the blocks
are right.

### The capture

One run per seed, recorded through `-probe NLCOL-load2` - the probe route, because all ten
statistics are ones the reference registers *locally* and `-record_gstats TRUE` never reaches a
local statistic. The probe list sets `capture mode "normal"` on every probe, so what is recorded is
every sample and not a bucket grid.

The export is the **summary** form (`-vector_header -vector_header_format HOSF#tT-vsmM`), clipped
to the measurement window with `-vector_min_time 5 -vector_max_time 30`, which
`fetch_reference.sh` records as `#@window` and `build_reference` checks against the case's own
window. That is a deliberate departure from `netlab-validate capture-reference`, which hardcodes
the series mode: at this operating point every statistic has tens of thousands of samples, so the
series route would be ten conversions and tens of megabytes of text per seed for numbers that the
summary gives as one row each. The departure costs two things, both measured and both recorded
here:

* **the clip is not exact at the edges.** MEASURED on a 60 s run of this scenario clipped to
  [10, 20] s: the summary's own Min Time came back as 9.9977 s and its Max Time as 20.0085 s. The
  converter includes the one sample immediately before the lower bound and the one immediately
  after the upper bound, so a clipped summary covers a window wider by at most one sample at each
  end. On the light segment that is 2 samples in about 5 000 (0.04 %) and on the loaded one 2 in
  about 12 000 (0.02 %) - one to two orders of magnitude below the per-seed spread the bands are
  sized from, and it does not bias the mean in either direction. The capture itself shows the lower
  half of this: the probed station's Load series of seed 1 begins at 4.98289 s, the tail of a frame
  that started before the window.
* **and the element count is one too many, which biases every `sum` UPWARDS by exactly one mean
  sample.** MEASURED 2026-12-10 by the audit (section 10), by re-running seed 1 on the reference
  simulator and exporting the same statistic as a raw series beside the summary: the summary's
  `# elements` for the probed station's `Load (bits/sec)` is 2958, and the series holds **2957**
  values plus one trailing row that is the converter's own end-of-vector marker and carries no
  value. The Sample Mean is the mean of the 2957, so `mean x count` - which is how a `sum` is taken
  from a summary (`header_value()`) - is high by one mean sample. The exact window sum is
  11 824 000 bits (1478 frames x 8000) against the 11 827 998.647 in `opnet.ref`. It is a
  systematic bias, not noise, and it is bounded by `1 / (count - 1)` per statistic. It adds to the
  edge effect of the bullet above, which also has a measured value now: the one pre-window sample
  the clip includes contributes **its own value** to the sum, which for a collision count is always
  1 and for a load is 0 or one payload depending on which member of the frame's pair it is (in seed
  1 it is a 0, so the Load sums carry the marker and nothing else). Both measured on seed 1:

  | statistic | count | true in-window sum | in `opnet.ref` | bias | band |
  |---|---|---|---|---|---|
  | `Load (bits/sec)` 29.7 % | 2958 | 11 824 000 | 11 827 998.65 | +0.0338 % | 2.696 % |
  | `Collision Count` 29.7 % | 196 | 194 | 196 | **+1.031 %** | 7.631 % |
  | `Traffic Received (bits/sec)` 29.7 % | 3118 | - | - | +0.032 % to +0.10 % | 2.981 % |
  | `Load (bits/sec)` 69.2 % | 6912 | - | - | +0.015 % to +0.044 % | 1.717 % |
  | `Traffic Received (bits/sec)` 69.2 % | 7164 | - | - | +0.014 % to +0.042 % | 1.855 % |
  | `Collision Count` 69.2 % | 3766 | - | - | +0.053 % | 3.249 % |

  The four rows without a hand-summed value were not exported as series during the audit; their
  bias is the marker (`1 / (count - 1)`) plus, for a load, one payload in the window sum if the
  pre-window sample happens to be a payload rather than a 0.

  The `mean` reductions - the attempts per frame and the frame delay - are untouched, because the
  mean column is the mean of the real samples. No verdict in section 8 moves: the largest of the
  six is 1.03 % against a 7.6 % band on a comparison that fails by 85 %, and correcting the four
  passing `sum` numbers downwards moves their differences from -0.257 %, +0.281 %, +0.101 % and
  +0.201 % to -0.223 %, +0.313 %, +0.116 % and +0.215 %, all still inside their bands. It is left
  uncorrected rather than patched, because a summary row cannot say whether its count includes the
  marker - the [10, 20] s export above does NOT include one, its count matching its series exactly
  - so the only honest fixes are to re-capture these twenty runs with the series route, or to teach
  the converter's own window to end before the vector does. Recorded as an open item in
  `sim/docs/validation.md` section 6.
* **the shape of a statistic cannot be checked from a summary.** The sibling case's E-V5 was found
  in the raw series and would have been invisible here. That lesson is why section 4 lists what is
  not compared instead of assuming the reductions cover everything.

The capture is driven by `~/netlab-oracles/opnet/ema/capture-eth-coax-collisions.sh`, which builds
the same commands `fetch_reference.sh` builds and writes the same staging-file header (it sources
`sim/tools/opnet/lib.sh` for it), but submits the whole seed list as **one** batch to the VM
instead of three calls per seed: the VM's poller runs one batch at a time and is shared by several
agents at once, so sixty queue slots for one capture would block everyone else for the duration.
`netlab-validate parse-export --case eth-coax-collisions` then turns the twenty staging files into
`sim/validation/reference/eth-coax-collisions/opnet.ref` offline, so the numbers can be re-derived
after a parser fix without touching the VM again.

### A measured trap worth recording

`op_cvov -m <name>` exported **nothing at all** - no file, no message, exit status 0 - for the
result-set names `NLCOL-t1` and `NLCOL-tt`, and worked for `NLCOL-load2-s1` and for `NLCOLt1`, all
four being the same container copied under four names. The names that work are the scenario's own
`net_name` plus a suffix, and a bare name with no hyphen at all; a two-part name whose first part
is not a scenario comes back empty and silent. `fetch_reference.sh` builds `${net_name}-s${seed}`,
so the harness is on the working side of this - but a conversion run by hand is not, and this cost
half an hour of looking for a fault in the scenario that was not there.

## 6. The bands, sized from the measurement before the verdict was looked at

Both sides were run for the case's twenty seeds first and reduced; then each band was computed
from the two spreads by one rule, applied mechanically to all ten:

    band = 3 * se(difference) / |reference mean|,
    se(difference) = sqrt(sd_ours^2 + sd_reference^2) / sqrt(20)

Three standard errors because a band below that would call the two samples' own noise a
disagreement, and a band above it would stop discriminating. Nothing in the rule looks at the
difference of the two means, so the bands were fixed before the verdict existed; the measured
inputs are below, rounded to four significant figures as the case declares them.

| statistic | offered load | reference mean | sd (ref) | sd (ours) | **band** |
|---|---|---|---|---|---|
| `Ethcoax.Load (bits/sec)` sum | 29.7 % | 11 964 000 | 2.559 % | 3.107 % | **2.696 %** |
| `Ethcoax.Traffic Received (bits/sec)` sum | 29.7 % | 11 971 200 | 3.018 % | 3.252 % | **2.981 %** |
| `Ethcoax.Collision Count` sum | 29.7 % | 221.75 | 11.02 % | 18.96 % | **7.631 %** |
| `Ethcoax.Transmission Attempts` mean | 29.7 % | 1.14691 | 1.363 % | 0.400 % | **0.9452 %** |
| `Ethcoax.Delay (sec)` mean | 29.7 % | 1.00551 ms | 1.638 % | 0.985 % | **1.278 %** |
| `Ethcoax.Load (bits/sec)` sum | 69.2 % | 27 731 200 | 2.069 % | 1.505 % | **1.717 %** |
| `Ethcoax.Traffic Received (bits/sec)` sum | 69.2 % | 27 887 600 | 1.723 % | 2.158 % | **1.855 %** |
| `Ethcoax.Collision Count` sum | 69.2 % | 3753.75 | 4.729 % | 6.760 % | **3.249 %** |
| `Ethcoax.Transmission Attempts` mean | 69.2 % | 2.08218 | 1.855 % | 0.992 % | **1.299 %** |
| `Ethcoax.Delay (sec)` mean | 69.2 % | 4.5054 ms | 15.91 % | 2.331 % | **10.69 %** |

The bands differ by a factor of eleven between the tightest and the loosest, and that is the
measurement talking rather than a judgement about which quantity matters. Two of the spreads are
worth reading on their own:

* the **offered load** spreads (2.6 % and 2.1 % on the reference side) are what a count of a
  Poisson process has to have: 1/sqrt(1488) = 2.59 % and 1/sqrt(3472) = 1.70 % over a 25 s window.
  A band tighter than that would have rejected the two generators for being random;
* the **loaded-point frame delay** has a reference-side spread of **15.9 %** over twenty seeds -
  six times ours. That is the single widest number in the case and it is a result in itself: at
  69 % offered load the reference simulator's own answer varies by that much between replications,
  which is what a system close to its knee looks like, and it is why this comparison needed twenty
  seeds and not three.

`tests/test_case_eth_coax_collisions.cpp` re-derives a lower bound for every band from the captured
sample itself (`3 * sd_reference / (|mean| sqrt(20))`, which is a true lower bound on three
standard errors of the difference whatever our spread is), so none of the ten can later be widened
without the test saying so.

## 7. Issue E-V6, found by this case

Recorded in full in `sim/docs/ethernet.md`. The short form: **two stations that defer to the same
transmission do not collide in our model unless they are equidistant from the transmitter**, which
at a loaded operating point is where almost every collision comes from. It is a defect of ours, it
is quantified, it is isolated to a three-station scenario, and it is **not fixed here** - fixing a
model so that a comparison looks better is the one thing this harness exists to prevent, and the
fix belongs to the ethernet module with its own tests.

## 8. Verdict: 6 pass, 0 fail, 4 inconclusive (2026-12-11); 4 pass, 0 fail, 6 inconclusive since 2026-12-17

`netlab-validate run eth-coax-collisions`, 2026-12-11, twenty paired seeds, window [5, 30) s,
after the E-V6 fix. **Section 11 is the before-and-after and what is still open**; the table and
the commentary below are this case's reading of the numbers as they stood that day.
**Section 13 is the current one**: the seven-state deference model of 2026-12-17 moved two of
these lines from `pass` to `inconclusive` inside their bands and left the residual where it was.
The verdict is `INCONCLUSIVE` under both.

| statistic | offered load | reference | ours | difference | band | verdict |
|---|---|---|---|---|---|---|
| `Ethcoax.Load (bits/sec)` sum | 29.7 % | 11 964 000 | 11 933 200 | -0.257 % | 2.696 % | pass |
| `Ethcoax.Traffic Received (bits/sec)` sum | 29.7 % | 11 971 200 | 12 004 800 | +0.281 % | 2.981 % | pass |
| `Ethcoax.Collision Count` sum | 29.7 % | 221.75 | 217.2 | -2.052 % | 7.631 % | inconclusive |
| `Ethcoax.Transmission Attempts` mean | 29.7 % | 1.14691 | 1.14564 | -0.111 % | 0.9452 % | pass |
| `Ethcoax.Delay (sec)` mean | 29.7 % | 1.00551 ms | 1.00870 ms | +0.317 % | 1.278 % | pass |
| `Ethcoax.Load (bits/sec)` sum | 69.2 % | 27 731 200 | 27 759 200 | +0.101 % | 1.717 % | pass |
| `Ethcoax.Traffic Received (bits/sec)` sum | 69.2 % | 27 887 600 | 27 956 400 | +0.247 % | 1.855 % | pass |
| `Ethcoax.Collision Count` sum | 69.2 % | 3753.75 | 3682.5 | -1.898 % | 3.249 % | inconclusive |
| `Ethcoax.Transmission Attempts` mean | 69.2 % | 2.08218 | 2.06112 | -1.012 % | 1.299 % | inconclusive |
| `Ethcoax.Delay (sec)` mean | 69.2 % | 4.5054 ms | 4.03982 ms | **-10.33 %** | 10.69 % | inconclusive |

**Nothing fails.** Six comparisons establish equivalence inside the band. Four read
`inconclusive`, which in this harness means the point estimate is inside the band but TOST cannot
establish equivalence at twenty seeds; three of those four are thin (-2.05 % against 7.63 %,
-1.90 % against 3.25 %, -1.01 % against 1.30 %) and the fourth, the loaded-point frame delay, is a
real residual. Section 11 has the numbers and what to test next. The light-load frame delay, which
was this case's one `inconclusive` before the fix, is now a pass at +0.317 %.

**What the four `inconclusive` lines are NOT.** They are not four independent open questions. The
collision count is the frames offered times the excess of the attempts per frame over 1 on both
sides (section 10.1), so the two collision counts and the loaded attempts per frame are three
readings of two quantities; and the reference's collision counts are each about two too high
(section 5), which makes our -2.05 % and -1.90 % closer to -1.2 % and -1.85 % against the true
in-window values. The loaded frame delay is the one that stands on its own.

### The verdict as it stood before the fix (2026-12-10), kept for the record

| statistic | offered load | reference | ours | difference | band | verdict |
|---|---|---|---|---|---|---|
| `Ethcoax.Load (bits/sec)` sum | 29.7 % | 11 964 000 | 11 933 200 | -0.257 % | 2.696 % | pass |
| `Ethcoax.Traffic Received (bits/sec)` sum | 29.7 % | 11 971 200 | 12 004 800 | +0.281 % | 2.981 % | pass |
| `Ethcoax.Collision Count` sum | 29.7 % | 221.75 | 33.15 | **-85.05 %** | 7.631 % | **fail** |
| `Ethcoax.Transmission Attempts` mean | 29.7 % | 1.14691 | 1.02221 | **-10.87 %** | 0.9452 % | **fail** |
| `Ethcoax.Delay (sec)` mean | 29.7 % | 1.00551 ms | 0.993598 ms | -1.185 % | 1.278 % | inconclusive |
| `Ethcoax.Load (bits/sec)` sum | 69.2 % | 27 731 200 | 27 759 200 | +0.101 % | 1.717 % | pass |
| `Ethcoax.Traffic Received (bits/sec)` sum | 69.2 % | 27 887 600 | 27 943 600 | +0.201 % | 1.855 % | pass |
| `Ethcoax.Collision Count` sum | 69.2 % | 3753.75 | 582.1 | **-84.49 %** | 3.249 % | **fail** |
| `Ethcoax.Transmission Attempts` mean | 69.2 % | 2.08218 | 1.16784 | **-43.91 %** | 1.299 % | **fail** |
| `Ethcoax.Delay (sec)` mean | 69.2 % | 4.5054 ms | 1.70002 ms | **-62.27 %** | 10.69 % | **fail** |

**What passed then was the control.** The traffic each MAC is handed and the traffic each MAC
decapsulates agree to within 0.3 % at both operating points, with equivalence established at
p < 0.006 in all four. Three of those four are **unmoved to the digit** by the E-V6 fix, which is
the check that the collisions it produced were not bought by changing the traffic; the fourth, the
loaded segment's carried traffic, rose by 12 800 bits over the twenty seeds - 1.6 frames, or 0.08
of a frame per seed - from +0.201 % to +0.247 % against its 1.855 % band. That is which side of
the window edge a frame's reception lands on, not a change in what the generators offer: both
offered-load controls are identical to the digit. So the two simulators offer the same Poisson traffic, build the same frames
and carry the same load over the same medium; the failures are not a difference in the generators,
in the frame geometry or in the medium's capacity.

**What fails is the contention machinery, by a factor.** Our stations collide 6.7 and 6.4 times
less often than the reference's, the excess of the attempts per frame over 1 is 15 % of theirs, and
at the loaded point our mean frame delay is 2.6 times smaller. The difference tests reject at
p < 1e-19 on every one of the five - these are not marginal.

**One line reads `inconclusive` and it is the honest answer.** The light segment's frame delay
differs by 1.185 % against a band of 1.278 %: the point estimate is inside the band, so the
comparison may not call it a failure, but the difference test rejects (p = 0.0091) and the
equivalence test does not (p = 0.41). The two means are distinguishable and the band is not quite
tight enough to establish equivalence either. That is section 2 of `sim/docs/validation.md` working
as designed, and it is left as it is: widening the band would turn it into a pass and tightening it
into a failure, and both would be decided by the author rather than by the data.

**No choice of band could have changed the five failures.** The smallest of them is 10.9 % against
a 0.945 % band and the largest 85 % against 7.6 %; to make them pass, the bands would have to be
multiplied by between 11 and 26. That is on the record because the fix did make them pass, and it
did so with **every band untouched**: the bands in the table above are the same numbers, computed
the same way from the same reference file.

### Determinism

`netlab-validate determinism eth-coax-collisions` and the reduced variant in
`tests/test_case_eth_coax_collisions.cpp` run seven requested configurations and report the
effective ones. This case reaches **two** partitions, which no other shared-medium case in the
catalogue can: the medium and its taps of one segment must stay together, but the two segments
exchange no events. Every number is bit-identical across all of them.

## 9. Cost

One run of ours is about 40 s of wall clock (30 simulated seconds, two segments, roughly 2.3 M
events) under ASan/UBSan, so the case's twenty seeds are about 13 minutes - which is more than the
rest of the validation suite put together. One run of the reference side is 1.8 s. That asymmetry
is worth stating plainly: the reference simulator is about twenty times faster than our
instrumented build on the same scenario, and it is the cost of our own runs, not of the capture,
that limits how many seeds a stochastic case can afford.

## 10. The independent audit (2026-12-10)

Every other case in the catalogue was audited by somebody who did not write it; this one was not,
and the question put to the audit was the only one that matters here: **are the five failures real
differences between the two Ethernet models, or artefacts of the case?** They are real. The verdict
of section 8 stands unchanged - 4 pass, 5 fail, 1 inconclusive - and the audit changed one
*explanation* (issue E-V6's stated cause, in `sim/docs/ethernet.md`) and found one small systematic
mis-parse on the reference side (section 5, the element count), neither of which moves a verdict.
What follows is what was checked, so that the next reader does not have to repeat it.

### 10.1 Is each compared quantity the same physical quantity on both sides?

Yes, and three independent things say so rather than one.

**The write sites, read on the real installation.** The reference's coax MAC registers and writes
each of the five exactly where ours does: `Collision Count` is a single sample of value 1.0 written
once on entry to the collision state, under the same "not a re-entry" guard as ours;
`Transmission Attempts` is one sample per completed transmission carrying the attempt counter, at
one site; `Delay (sec)` is one sample per decapsulated frame at the receiver, computed there as the
current time minus the frame's own stamp time, which a retransmitted copy keeps - so it contains
every failed attempt, as ours does. `Load (bits/sec)` and `Traffic Received (bits/sec)` are each
written as a **pair** per frame, the payload and a 0: for the received traffic both at the same
instant, exactly as ours, and for the load the 0 only when the frame is finished, which is the
"held level" of issue E-V5. The pair is why every rate in this case is compared as a `sum` and
never as a `mean`: a `mean` of the reference's Load would read *half* the payload per frame, and
the comparison would be a factor of two out for a reason that has nothing to do with Ethernet.
Measured on the seed-1 series: the values are exactly {0, 8000} and the two members of a load pair
are 820.8 us apart, one frame time. Both sides count the **payload** and not the frame - the
reference writes the size of the decapsulated packet it hands up and of the packet its LLC handed
down - which the sum against the closed form also says.

**The arithmetic, on each side separately.** The collision count and the attempts per frame are
tied together on each side by `collisions = frames x (attempts - 1)`, and both sides satisfy it:
0.1469 x 1495 = 219.6 against 219.75 and 1.0822 x 3466 = 3751 against 3751.75 on the reference
side (using the collision counts corrected for the two edge artefacts of section 5),
0.0222 x 1492 = 33.1 against 33.2 and 0.1678 x 3470 = 582.3 against 582.1 on ours. That settles
the two semantic questions a reader is right to ask. "Collision Count" is per **station and per
collision it took part in**, not per segment and not cumulative: a station of a six-station segment
that counted every collision on the medium would read about three times its own excess attempts,
and it reads them to within half a percent. And "Transmission Attempts" has the same denominator on
both sides - one sample per frame whose transmission finished - which the counts confirm directly:
seed 1's attempts series holds 1479 real samples and its load series 1478 payload writes, each
with one sample before the window, so inside [5, 30) s it is 1478 and 1478 - exactly one attempts
sample per frame offered.

The cost of that consistency is that **the collision count and the attempts per frame are two
readings of one quantity**, so section 8's five failures are four independent ones. The audit's
recommendation is not to drop either - they fail for the same reason and each is a check on the
other's pairing - but to read "5 fail" as what it is.

**The frame geometry and the medium, from the capture.** The reference's minimum frame delay over
the window is 820.95 us on both segments of both audit seeds (1 and 4001, and of the captured seed
1 before them), which is `(8000 + 208) / 1e7 + 1.5e-7`
to the last digit: it pins the payload at 8000 bits, the wire overhead at 208 bits with the 64-bit
preamble counted, the rate at 10 Mbit/s and **one tap-to-tap propagation at 150 ns**, which is the
geometry our side is built with. No pairing in the case depends on an assumption about any of them.

### 10.2 Does our model correspond to the reference scenario, number by number?

Checked against the generator (`NLCOLgen.em.c`, read outside the repository) line by line, and
against the capture where the capture can see it:

| quantity | reference scenario | ours | checked how |
|---|---|---|---|
| segments | 2, independent, 500 m apart in the metre grid | 2 `eth_bus_medium` with no stream between them | generator; the separation cannot matter, there is no path |
| stations per segment | 6, at x = 30 i m on a straight line | 6, tap offsets 150 ns x i | generator |
| per-metre delay | 5e-9 s/m x 30 m = 150 ns a hop | 1.5e-7 s a hop | generator **and** the 820.95 us minimum delay |
| data rate | 10 Mbit/s on the bus link | `kRate10M` | generator |
| payload | `Packet Size constant (1000)`, in BYTES | 8000 bits | generator (it divides by 8 itself) **and** the minimum delay |
| interarrival | `exponential (0.0168)` / `exponential (0.0072)`, a MEAN | `exponential (0.0168)` / `(0.0072)` | generator **and** the offered-load control, which agrees to 0.3 % |
| ON / OFF state | `constant (1e+06)` / `constant (0.0)`: always on | always on | generator |
| start time | `constant (0.1)`, every station the same instant | 0.1, every station | generator |
| destination | `s * 6 + (i + 1)`, last one back to `i - 1` | the same expression | generator |
| probed station | index 2 of each segment, five probes on its `mac` module, capture mode "normal" | station 2 of each segment | generator's probe list |
| duration / seed | `-duration 30 -seed <s>` | 30 s | the `meta command` line of `opnet.ref` |

Nothing in that table is a mismatch. The two that could not be read off the generator - that
`exponential` takes a mean and not a rate, and that `Packet Size` is in bytes - are both pinned by
measurement instead: the offered load agrees within 0.3 % at both operating points, which it cannot
do if either is wrong by the factors involved (8x and a reciprocal).

### 10.3 Window and aggregation

**The warm-up's justification was measured at the wrong frame geometry, and the audit re-measured
it.** Section 3 says the 5 s warm-up is sized from a 60 s run "of this scenario". The export files
that sentence quotes - their Min Time of 9.9977 s and Max Time of 20.0085 s are the numbers in
section 5 - carry a maximum Load value of 2000 and a minimum frame delay of 220.95 us, so they were
taken when `NLCOL-load2` was generated with a **250-byte** payload: the same two offered loads, but
a frame four times shorter and a frame rate four times higher, which is exactly what a settling
time depends on. So the audit re-ran the study at the case's own geometry - two 60 s runs, seeds 1
and 4001, summary exports clipped to [0.1, 5], [5, 10], [10, 20], [20, 40] and [40, 60] s:

| sub-window | collisions/s, 69.2 % (seed 1 / seed 4001) | attempts per frame, 69.2 % |
|---|---|---|
| [0.1, 5] | - / 142.7 | - / 2.095 |
| [5, 10] | 169.0 / 156.8 | 2.195 / 2.195 |
| [10, 20] | 146.9 / 159.7 | 2.101 / 2.119 |
| [20, 40] | 146.6 / 147.7 | 2.051 / 2.067 |
| [40, 60] | 150.9 / - | 2.102 / - |

No trend in either column, and the earliest sub-window of all - [0.1, 5] s, which contains the
instant every station starts - sits at the **bottom** of the collision range rather than the top.
The spread across the nine measurements is about +-8 % on the collisions per second, which is what
sub-windows of 5 to 20 s have to have given a per-window Poisson spread of 2 to 4 %. So the
conclusion survives the correction: this scenario is stationary from the start at both operating
points and 5 s of warm-up is ample. What does not survive is the provenance of the sentence, and
the general lesson is the one the catalogue keeps relearning - a measurement is about the
parameters it was taken at.

Otherwise: the same window, with the edge effects of section 5 and nothing else. Ours reduces over
`[warmup, duration) = [5, 30)` s, half-open, summing or averaging the samples inside it
(`reduce()` in `src/reduction.cpp`); the reference's summary row is clipped to the same bounds and
covers `[4.98289, 30]` s in seed 1, one sample wider at the lower edge. The estimators are the same
arithmetic on both sides - a sum of per-frame samples, or their unweighted mean - which is the point
of comparing a rate as a window sum rather than as a converter-side rate. The one real defect here
is the element count, quantified in section 5: `sum` is biased up by one mean sample on the
reference side, by between 0.014 % and 1.03 % depending on the statistic, and no verdict moves.

### 10.4 Was the reference capture parsed correctly?

**Re-derived from the real simulator, not from the file.** Seed 1 of `NLCOL-load2` was re-run on
the reference simulator during the audit (3,325,353 events, 0.25 s) and exported three times: the
same summary the capture used, and the raw sample series of the probed station's `Load (bits/sec)`
and `Collision Count`, all three clipped to the same window. Results:

* **all ten of seed 1's numbers reproduce bit for bit** what `opnet.ref` holds for seed 1 - the
  same 17 digits in every column. So the scenario in the model directory is still the one that was
  captured, the reference simulator is deterministic in its seed, and the staging files the
  `.ref` was built from were not corrupted or mixed up between statistics;
* the probed station's window sum, **summed by hand from the 2957 raw values**, is 11 824 000 bits:
  1478 pairs of {8000, 0} and one leading 0. `opnet.ref` holds 11 827 998.647, high by exactly one
  mean sample - the element-count defect of section 5, which is where it was found;
* the collision count re-derives as a plain count, from its own raw series exported the same way:
  196 elements, every one of value 1 (variance 0, min 1, max 1), of which one is the end-of-vector
  marker and one sits at 4.89503 s, before the window. So the station took part in **194**
  collisions inside [5, 30) s where `opnet.ref` holds 196 - the two edge artefacts of section 5,
  each worth one collision here, and 1.03 % together on a comparison that fails by 85 %;
* the delay mean (0.00101554177333654 s) and the attempts mean (1.1311697092630155) are the
  converter's own mean columns, unaffected, and both appear unchanged in the file.

The converter column letters the capture pinned (`HOSF#tT-vsmM`) match the columns the export
actually carries, in that order, and `build_reference` reads the right ones: `#` for the count, `-`
for the sample mean, `t`/`T` for the window the capture covered.

### 10.5 Could the arithmetic seed list produce this?

No, and the bound is four orders of magnitude short.

Section 12.1 measures a lattice in the **first** random draw of a reference run, and measures its
worst bias at about 8 % of that draw's support. Here every compared number is a sum or a mean over
the 1478 (segment a) or 3466 (segment b) frames one run offers, each with its own draws, so a bias
confined to the first draw of the run can move a window sum by at most one frame in 1478 - 0.068 %
- and the collision count by at most one collision in 196, 0.51 %. 8 % of one draw's support is
0.005 % of the aggregate. The disagreements are 85 %, 11 % and 44 %.

Three further facts point the same way. The twenty captured values are not a lattice and not a
sweep: Spearman's rank correlation with the position in the seed list is between -0.04 and -0.59
across the ten statistics, with no monotone run, and the five statistics the case fails on sit at
-0.11, -0.13, -0.29, -0.35 and -0.30. Their spreads are what independent replications must have
rather than what a swept lattice would have - the offered load's 2.56 % against the 1/sqrt(1478) =
2.60 % of a Poisson count, and the collision count's 11.0 % against the 1/sqrt(221) = 6.7 % of a
Poisson count plus the clustering collisions genuinely have. And both sides use the *same* seed
list, so a lattice would have to bias the two simulators in opposite directions by a factor of six
and a half. The open item of `seeds_arithmetic_ok` - re-capture over a sampled seed list and check
the four passes - stands; it is not an open question about the five failures.

### 10.6 Does our side's explanation hold in the code?

Partly, and the audit corrected it. The *magnitude* and the *geometry* of issue E-V6 hold and are
now quantified from first principles (`sim/docs/ethernet.md`): our model can collide on 4 of the
20 (transmitter, partner) pairs the probed station of a six-tap line sees, 20 %, and 20 % of the
reference's collisions per frame predicts ours to within 1.3x at both operating points. The *stated
cause* did not hold: the issue said the medium signals carrier "with no propagation delay", and it
does not - `BusMedium` schedules every tap's carrier boundary at the tap-to-tap distance. Two new
tests in `tests/test_case_eth_coax_collisions.cpp` measure both halves (two stations 20 us of cable
apart collide where co-located ones defer; the suppressed station's deference intervals are
2F + 2g, so it senses the second carrier and defers again rather than never sensing it). The defect
is the same-timestamp tie alone, and it falls to the source-module term of our event key because
every module in this model runs at priority 0 and the medium is created before any station.

**And that reading is what the fix was built on, which is the audit's own vindication**
(2026-12-11): the tie was resolved in the deference process against IEEE 802.3 clause 4.2.3.2.1,
the geometric count predicted the magnitude in advance, and the case's five failures became six
passes and four inconclusives with every band untouched. Had the audit not falsified the "no
propagation delay" wording, the fix would have been attempted in `BusMedium`, where there was
nothing wrong.

### 10.7 What the audit did NOT establish

* that the four passing numbers and the inconclusive one are unaffected by the seed lattice. That
  needs the re-capture `seeds_arithmetic_ok` asks for, and this audit did not run it;
* that the *shapes* agree. Everything here is a reduction of a summary row, and section 5 already
  says a summary cannot show a shape. E-V5 was found in a series and would be invisible here;
* anything about `Deference Time (sec)`, still the first statistic to add, and still the most
  direct measure of what this case is about - the audit used it on our side only, in the isolation
  tests.

### 10.8 Everything the audit changed, in one list

1. **E-V6's stated cause** (`sim/docs/ethernet.md`): the medium does carry the per-tap propagation
   delay, and the defect is the same-timestamp tie alone. Two new tests measure both halves.
2. **E-V6's magnitude is now derived** rather than only observed: the geometric count (20 % of the
   deferring pairs) and a first-principles collision rate, which together account for the whole
   factor at both operating points and put the reference's own rate where theory puts it.
3. **The element-count bias** on every `sum` from a summary export (section 5), measured against
   raw series re-exported from the reference simulator, bounded per statistic, and recorded in
   `sim/docs/validation.md` as an open item.
4. **The warm-up's provenance** (section 3 and 10.3): the sub-window study behind it was run at a
   250-byte payload; re-run at this case's geometry over two seeds, the conclusion holds.
5. **The window's frame count** (section 3): 8 900 and 20 800, not 12 500 and 29 200 - the old
   figures were seven stations over 30 s instead of six over 25.
6. **That the collision count and the attempts per frame are two readings of one quantity**
   (section 10.1), so "5 fail" is four independent failures and one corroboration.
7. Nothing in the model, nothing in a band, nothing in the verdict, and nothing in `opnet.ref`.
   The model changed the next day, in the ethernet module and against 802.3, and the bands and
   `opnet.ref` still have not: section 11.

## 11. The E-V6 fix, and what it left open (2026-12-11)

The audit's cause survived contact with the standard, and the defect it named is fixed in the
ethernet module - `sim/docs/ethernet.md`, issue **E-V6**, which has the clause, the rule, the two
latent defects the fix exposed and the tests at three levels. What belongs here is only what it
did to this case.

**Nothing in this case changed.** Not a band, not a seed, not a window, not a reduction, not
`opnet.ref`. The same command against the same reference file:

| statistic | load | reference | before | after | band | verdict before -> after |
|---|---|---|---|---|---|---|
| `Collision Count` sum | 29.7 % | 221.75 | 33.15 (-85.05 %) | 217.2 (-2.05 %) | 7.631 % | fail -> inconclusive |
| `Transmission Attempts` mean | 29.7 % | 1.14691 | 1.02221 (-10.87 %) | 1.14564 (-0.11 %) | 0.9452 % | fail -> **pass** |
| `Delay (sec)` mean | 29.7 % | 1.00551 ms | 0.993598 ms (-1.19 %) | 1.00870 ms (+0.32 %) | 1.278 % | inconclusive -> **pass** |
| `Collision Count` sum | 69.2 % | 3753.75 | 582.1 (-84.49 %) | 3682.5 (-1.90 %) | 3.249 % | fail -> inconclusive |
| `Transmission Attempts` mean | 69.2 % | 2.08218 | 1.16784 (-43.91 %) | 2.06112 (-1.01 %) | 1.299 % | fail -> inconclusive |
| `Delay (sec)` mean | 69.2 % | 4.5054 ms | 1.70002 ms (-62.27 %) | 4.03982 ms (-10.33 %) | 10.69 % | fail -> inconclusive |

`summary: 4 pass, 5 fail, 1 inconclusive, 0 without reference, 0 error` became
`summary: 6 pass, 0 fail, 4 inconclusive, 0 without reference, 0 error`, and the ctest gate's
pinned line in `sim/modules/validate/CMakeLists.txt` moves with it. The verdict is still not
`PASS`, so the case still does not join `netlab_validate_suite`: `run` exits 2 on an inconclusive
verdict.

**The controls.** Three of the four offered- and carried-traffic numbers are identical to the
digit. The fourth, the loaded segment's carried traffic, rose by 12 800 bits over twenty seeds -
1.6 frames - from +0.201 % to +0.247 % against a 1.855 % band, which is window-edge placement. The
two *offered* loads are identical, so the generators were untouched; that is the evidence that the
collisions were produced rather than purchased.

**One parameter choice, settled by measurement.** 802.3 leaves the length of
`interFrameSpacingPart1` to the implementer (clause 4.2.7.2: 0 to 2/3 of the gap). The whole
twenty-seed case was run at both ends of that range and the two reports are **byte-identical**
(`md5sum` agrees). On a line of taps every carrier that can arrive at a decisive instant arrives at
the *end* of the gap, never inside Part 1, so this scenario cannot see the parameter - which is the
case confirming the geometry that the fix was derived from.

### What is still open, and it is one number

Of the four `inconclusive` lines, three are thin and coupled. `inconclusive` here means the point
estimate is inside the band and TOST cannot establish equivalence at twenty seeds - not that the
two disagree. The two collision counts are -2.05 % and -1.90 % against bands of 7.63 % and 3.25 %,
and the reference's own counts are each about two too high (section 5), which puts us at about
-1.2 % and -1.85 % of the true in-window values. The loaded attempts per frame are -1.01 % against
1.30 %, and they are the same quantity as the collision count (section 10.1). More seeds would
resolve all three; the band rule would not have to move.

**The real residual is the loaded-point frame delay: 4.03982 ms against 4.5054 ms, 10.33 % low,
difference test p = 0.046, equivalence p = 0.47.** It is inside its 10.69 % band by a margin of
0.36 percentage points, so the case cannot call it a failure, and it is the one line here that is
not a reading of something else.

Its direction is the information. We now collide at the reference's rate - the collision count and
the attempts per frame say so at both loads - and we still deliver a frame sooner, so what differs
is **how long a frame waits**, not how often it fails. Three candidates, in the order worth
testing, and each is a measurement rather than a guess:

1. **the backoff slot and the instant it starts counting.** Half a slot time (25.6 us) over the
   1.06 collisions per frame this operating point averages is 27 us against a 466 us gap - of the
   right order, and the cheapest to check: `Ethcoax.Transmission Attempts` already agrees, so the
   *number* of backoffs is right and only their *length* could be wrong;
2. **the MAC's own subqueue.** `Delay (sec)` is written from the instant the payload was accepted,
   so it carries the queue wait, and at 69 % offered load the queue is where most of 4.5 ms lives.
   A difference here would not touch the collision count at all, which fits what is observed
   better than (1) does;
3. **the jam and the recovery after it** - the instant a station is free to retry, against the
   standard's `jamSize` and collision-detect delay.

**`Ethcoax.Deference Time (sec)` is still the statistic this case wants**, and it now has a second
reason: it separates (1) from (2). Both sides register it, our deference process writes it, and
section 10.7 asked for it before any of this was fixed. Adding it is the next piece of work on this
case, and it would turn the residual from a ranked list into a measurement.

## 12. The re-capture of 2026-12-12, and what the terminator correction moved

Section 5 left the element-count defect **uncorrected on purpose**: a summary row cannot say
whether its count includes the converter's end-of-vector marker, so the honest options were to
re-capture with the series route or to end the converter's window before the vector does.

A third one turned out to exist and is what `sim/modules/validate/src/opnet_export.cpp` now does:
the marker's instant is always the vector's last grid point, so a row whose `Max Time` equals the
run's `-duration` has counted the marker and a row whose `Max Time` stops short has not. It is
decidable from the file - as long as the file says what the run's duration was. The 2026-12-10
staging of this case predates the `#@duration` record that `nl_stage_header` now writes, so the
correction could not reach it, and adding the record to those files by hand would have been
inventing provenance. The twenty runs were therefore re-captured.

**The re-capture.** `~/netlab-oracles/opnet/ema/capture-eth-coax-collisions-2.sh`, one VM batch,
into a fresh staging directory (`refroot/eth-coax-collisions/staging-2026-12-12`, the 2026-12-10
staging untouched beside it). Same scenario, same twenty seeds - checked line by line against
`c.seeds` in `case_eth_coax_collisions.cpp` on the day - same `-duration 30`, same window clip,
same converter format. Two seeds (1 and 4001) were ALSO exported as the unclipped raw series into
`staging-2026-12-12-series`, so the two forms can be reconciled instead of trusted. The whole set
took about two minutes of VM time.

**The runs are the same runs.** Every column of every statistic of seed 1 comes back identical to
the 2026-12-10 capture to all 17 printed digits, which is the determinism check that makes the
re-capture a re-export rather than a new experiment.

**The correction verified rather than assumed**, by reconciling seed 1's summary against its own
series, all ten keys (`~/netlab-oracles/opnet/ema/col2-reconcile.py`):

* `Max Time` is exactly 30 on all ten, and the series carries **no row at all at t = 30** besides
  the terminator - the coax MAC has no end-of-run flush, which is a separate measurement
  (`sim/docs/ethernet.md`) and is what makes `Max Time == duration` a test for the marker and not
  for a real last sample;
* `# elements - 1` equals the number of rows the clip really kept, on all ten;
* `Sample Mean x (# elements - 1)` equals the sum of those rows **exactly**, on all ten.

**What it moved.** Exactly the six `sum` reductions, by one mean sample each, downwards:

| key | before | after | change |
|---|---|---|---|
| `a2.mac Ethcoax.Collision Count sum` | 221.75 | 220.75 | -1 collision |
| `b2.mac Ethcoax.Collision Count sum` | 3753.75 | 3752.75 | -1 collision |
| `a2.mac Ethcoax.Load (bits/sec) sum` | 11 963 998.798608275 | **11 960 000** | -0.0334 % |
| `a2.mac Ethcoax.Traffic Received (bits/sec) sum` | 11 971 198.662327327 | **11 967 200** | -0.0334 % |
| `b2.mac Ethcoax.Load (bits/sec) sum` | 27 731 199.621502258 | **27 727 200** | -0.0144 % |
| `b2.mac Ethcoax.Traffic Received (bits/sec) sum` | 27 887 599.426108472 | **27 883 600** | -0.0143 % |

The four `mean` reductions (the two frame delays and the two attempts-per-frame) are unchanged to
the last digit, which is the expected result: the converter's mean column is the mean of the real
samples and the marker was never in it.

The four bit-counting numbers are now **exact multiples of 8000**, which they have to be - an
impulse series of 8000-bit payloads cannot sum to anything else - and were not before:
11 960 000 / 8000 = 1495.0 frames per seed on average. For seed 1 alone the new number is
11 824 000, which is the value section 10.4's audit summed **by hand** from the 2957 raw values.
So the file now holds what the hand count holds.

**What the re-capture did NOT fix, and it is the other half of section 5's first bullet.** The
converter's lower clip keeps exactly **one** row at the instant it reports as `Min Time`, and that
instant is the last sample at or before the bound - so one pre-window sample is still inside every
number. Its contribution is its own value: 0 for the loads of seed 1 (which is why their sums are
now exact), and **1** for a collision count, so seed 1's `a2.mac` collision sum is 195 where the
true count over [5, 30) s is 194. That residual is bounded by one sample per statistic per seed,
it is the smaller half of the two biases section 5 measured, and nothing in a summary export can
remove it. Re-capturing this case as a series would.

Also measured in passing, and worth having written down because a recount that does not know it
comes out one row high: where several rows share the `Min Time` instant - the impulse pair of a
rate statistic - the clip keeps only one of them. That is why a naive "every series row between
`Min Time` and `Max Time`" recount reconciles on eight of the ten keys and is one high on the two
`Traffic Received (bits/sec)` keys, whose boundary instant carries a pair.

**No band, no verdict and no tolerance was touched by this re-capture**, and none of the six
changes is close to its band - the largest is 0.033 % against 2.696 % and the collision counts move
by 0.45 % and 0.027 % against 7.631 % and 3.249 %. Section 8's verdict line is reproduced before
and after in the commit that carries this.

### 12.1 The two export routes, through the repository's own parser

The two seeds captured in both modes were also both put through `netlab-validate parse-export
--case eth-coax-collisions`, which reduces a series over the case's own half-open window
[5, 30) s and a summary through `header_value()`. Comparing the two files, seed by seed:

| key | summary route | series route | difference |
|---|---|---|---|
| `a2.mac Ethcoax.Load (bits/sec) sum` (seeds 1, 4001) | 11 824 000 / 11 784 000 | **identical** | 0 |
| `a2.mac Ethcoax.Traffic Received (bits/sec) sum` | identical | **identical** | 0 |
| `b2.mac Ethcoax.Load (bits/sec) sum` | identical | **identical** | 0 |
| `b2.mac Ethcoax.Traffic Received (bits/sec) sum` | identical | **identical** | 0 |
| `a2.mac Ethcoax.Collision Count sum` | 195 / 197 | 194 / 196 | **+1 each** |
| `b2.mac Ethcoax.Collision Count sum` | 3765 / 3920 | 3764 / 3919 | **+1 each** |
| the four `mean` keys | - | - | 5th-6th digit |

So after the terminator correction the four bit-counting sums agree **exactly** between a clipped
summary export and the raw series reduced over the measurement window - which is the cleanest
statement of the correction being right, because the two routes share no arithmetic. The collision
counts differ by exactly the one pre-window sample the lower clip keeps, which the half-open
window of the series route excludes, and the means by that same one sample out of a few thousand.
That residual is the only part of section 5's two biases left, and a summary export cannot remove
it.

### 12.2 `netlab-validate run eth-coax-collisions`, before and after

Same build (the development build: unoptimised, ASan + UBSan; an interface build is about thirty
times faster and the numbers would be identical because the simulator is deterministic in its
seed), same twenty runs of ours, only the reference file changed.

    before:  summary: 6 pass, 0 fail, 4 inconclusive, 0 without reference, 0 error   verdict: INCONCLUSIVE
    after:   summary: 6 pass, 0 fail, 4 inconclusive, 0 without reference, 0 error   verdict: INCONCLUSIVE

Per key, the relative difference our side shows against theirs:

| key | before | after |
|---|---|---|
| `a2.mac Ethcoax.Load (bits/sec) sum` | -0.257 % pass | **-0.224 % pass** |
| `a2.mac Ethcoax.Traffic Received (bits/sec) sum` | +0.281 % pass | **+0.314 % pass** |
| `a2.mac Ethcoax.Collision Count sum` | -2.052 % inconclusive | **-1.608 % inconclusive** |
| `a2.mac Ethcoax.Transmission Attempts mean` | -0.111 % pass | -0.111 % pass |
| `a2.mac Ethcoax.Delay (sec) mean` | +0.317 % pass | +0.317 % pass |
| `b2.mac Ethcoax.Load (bits/sec) sum` | +0.101 % pass | **+0.115 % pass** |
| `b2.mac Ethcoax.Traffic Received (bits/sec) sum` | +0.247 % pass | **+0.261 % pass** |
| `b2.mac Ethcoax.Collision Count sum` | -1.898 % inconclusive | **-1.872 % inconclusive** |
| `b2.mac Ethcoax.Transmission Attempts mean` | -1.012 % inconclusive | -1.012 % inconclusive |
| `b2.mac Ethcoax.Delay (sec) mean` | -10.334 % inconclusive | -10.334 % inconclusive |

Nothing changed verdict, nothing came near its band, and the four `mean` keys did not move at all.
The largest move is the light segment's collision count, 0.44 percentage points of a 7.631 % band,
and it moves in the direction section 10.4 predicted it would: our collision counts are closer to
the reference's than the uncorrected file said. `netlab_validate_tests` passes whole (140 cases,
24 753 assertions), including the band-sizing check in
`test_case_eth_coax_collisions.cpp`, which is computed from the captured spread and therefore sees
the new numbers.

## 13. The seven-state deference model, and what it did to this case (2026-12-17)

`eth_defer_v2` was brought from two states to the reference's seven, and the MAC's
`Ethcoax.Frame Waiting` was wired to it - see `sim/docs/ethernet.md`, "The coax deference process",
for the machine and `sim/docs/ethernet.md` issue **E-V6** for why the residual below was the
reason to do it. Nothing in this case changed: not a band, not a seed, not the window, not a
reduction, not `opnet.ref`. The same command, the same reference file, the development build
(GCC 15, Debug, ASan+UBSan), 20 paired seeds, window [5, 30) s:

| statistic | load | reference | two states | seven states | band | verdict |
|---|---|---|---|---|---|---|
| `Load (bits/sec)` sum | 29.7 % | 1.1960e7 | 1.19332e7 (-0.224 %) | 1.19420e7 (-0.151 %) | 2.696 % | pass -> pass |
| `Traffic Received (bits/sec)` sum | 29.7 % | 1.19672e7 | 1.20048e7 (+0.314 %) | 1.17552e7 (-1.772 %) | 2.981 % | pass -> **inconclusive** |
| `Collision Count` sum | 29.7 % | 220.75 | 217.2 (-1.608 %) | 209.75 (-4.983 %) | 7.631 % | inconclusive -> inconclusive |
| `Transmission Attempts` mean | 29.7 % | 1.14691 | 1.14564 (-0.111 %) | 1.14056 (-0.554 %) | 0.9452 % | pass -> **inconclusive** |
| `Delay (sec)` mean | 29.7 % | 1.00551 ms | 1.00870 ms (+0.317 %) | 1.00425 ms (-0.126 %) | 1.278 % | pass -> pass |
| `Load (bits/sec)` sum | 69.2 % | 2.77272e7 | 2.77592e7 (+0.115 %) | 2.75656e7 (-0.583 %) | 1.717 % | pass -> pass |
| `Traffic Received (bits/sec)` sum | 69.2 % | 2.78836e7 | 2.79564e7 (+0.261 %) | 2.78960e7 (+0.044 %) | 1.855 % | pass -> pass |
| `Collision Count` sum | 69.2 % | 3752.75 | 3682.5 (-1.872 %) | 3651.45 (-2.699 %) | 3.249 % | inconclusive -> inconclusive |
| `Transmission Attempts` mean | 69.2 % | 2.08218 | 2.06112 (-1.012 %) | 2.05939 (-1.095 %) | 1.299 % | inconclusive -> inconclusive |
| `Delay (sec)` mean | 69.2 % | 4.5054 ms | 4.03982 ms (-10.334 %) | 3.95900 ms (-12.128 %) | 10.69 % | inconclusive -> inconclusive |

`summary: 6 pass, 0 fail, 4 inconclusive` became
`summary: 4 pass, 0 fail, 6 inconclusive`, and the ctest gate's pinned line in
`sim/modules/validate/CMakeLists.txt` moves with it. The verdict is `INCONCLUSIVE` either way, so
the case still does not join `netlab_validate_suite`.

**The residual did not close, and it did not widen either.** The loaded frame delay reads -12.13 %
where it read -10.33 %, and that difference is **inside this measurement's own noise**: at twenty
seeds our loaded delay has a standard deviation of 0.71 to 1.01 ms on a mean of about 4 ms, so the
standard error of the mean is around 5 % and the two 95 % confidence intervals -
[3.706, 4.373] ms before and [3.486, 4.432] ms after - contain each other's point estimates. The
honest reading is **unchanged, still about a tenth low**, not "worse". Nothing in this case can
separate a 1.8-percentage-point move from zero, which is itself part of the answer: section 11's
three candidates are each of this size, so **this case at twenty seeds cannot test them one at a
time** and the next step has to be either more seeds or a statistic that is not the delay.

**Why two light-point lines slipped from `pass` to `inconclusive`, and why it is not a behaviour
change.** Both are inside their bands - -1.77 % of a 2.98 % band, -0.55 % of a 0.945 % band - and
both are at the LIGHT point, where the per-second rate series holds about 25 samples in the window
so one sample crossing the window edge is worth about 4 %. What moved them is not deference: the
new wire from the MAC to the deference process puts events in the queue that were not there
before, every later event's sequence number shifts with it, and our event key breaks same-time ties
on that sequence. That re-randomises which of two simultaneous events wins, and the light point's
statistics are the ones sensitive to it. Two checks say the model itself did not lose anything:

* **nothing is dropped.** A six-station segment at the loaded interval, six seeds, 6 s each: the
  frames every station offers equal the frames its neighbour receives, to within the handful still
  in flight at the cutoff (0, 0, 0, 1, 2, 2 frames of about 4900). No station stalls and no
  station exhausts the 16-attempt limit;
* **the three `[isolation]` geometries still read 1.64 collisions per forced event**, which is the
  derived value section 10 of these notes used to pin E-V6, and
  `tests/test_case_eth_coax_collisions.cpp` asserts it on all three.
