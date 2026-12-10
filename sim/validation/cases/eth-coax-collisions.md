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
| `duration_s` / `warmup_s` | 30 / 5 | the measurement window [5, 30) s holds about 12 500 frames on the light segment and 29 200 on the loaded one. The warm-up is sized from a measurement rather than from a habit: the reference's own window-clipped sub-window means over a 60 s run of this scenario are stationary from 10 s onward to within the run-to-run spread (section 6), and the queue at the loaded point settles within about a second. The duration is a compromise with the cost of the suite: one run of ours is about 40 s and the case runs 20 of them (section 9). |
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
  sized from, and it does not bias the mean in either direction.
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

## 6. The comparison

See section 8 for the verdict table and section 7 for the disagreement it found.

## 7. Issue E-V6, found by this case

Recorded in full in `sim/docs/ethernet.md`. The short form: **two stations that defer to the same
transmission do not collide in our model unless they are equidistant from the transmitter**, which
at a loaded operating point is where almost every collision comes from. It is a defect of ours, it
is quantified, it is isolated to a three-station scenario, and it is **not fixed here** - fixing a
model so that a comparison looks better is the one thing this harness exists to prevent, and the
fix belongs to the ethernet module with its own tests.

## 8. Verdict

See `sim/docs/validation.md` section 6 for the table in the project-wide form.

## 9. Cost

One run of ours is about 40 s of wall clock (30 simulated seconds, two segments, roughly 2.3 M
events) under ASan/UBSan, so the case's twenty seeds are about 13 minutes - which is more than the
rest of the validation suite put together. One run of the reference side is 1.8 s. That asymmetry
is worth stating plainly: the reference simulator is about twenty times faster than our
instrumented build on the same scenario, and it is the cost of our own runs, not of the capture,
that limits how many seeds a stochastic case can afford.
