# Case notes: `ptp-link-throughput-delay`

The case itself is `ptp_link()` in `sim/modules/validate/src/cases.cpp`; its model is built by
`build_ptp_model()` in `sim/modules/validate/src/runner.cpp`. This file is the long form of the
argument: why the parameters are what they are, how the reference-side statistic names were
settled, why the window is offset by 5 ms, and what the capture of 2026-12-10 did and did not
confirm. Nothing here is read by any program.

**Clean room.** Everything below is a measurement of the reference simulator described in our own
words, with the command that produced it. The generator that builds the reference scenario is
`nlptp.em.c` in `~/netlab-oracles/opnet/ema/`, outside this repository, and so is the capture
driver `nlptp_capture.sh`.

## What the case is

One host sends one 1000-bit packet every 10 ms over a 1 Mbit/s point-to-point link with a 2 ms
propagation delay; the peer sinks them. Nothing in it is random on either side, so every compared
number is exact and the case is a regression test for two pipeline stages - the transmission delay
and the propagation delay - and for the `.nlm` path, because the model is built, serialised, read
back and only then instantiated.

It is the smallest case in the suite and deliberately so: it is the one whose disagreement could
only be a defect in the link pipeline itself, with no protocol, no queue and no contention above
it to argue about.

## Every parameter, and its counterpart on the other side

| ours | value | reference side |
|---|---|---|
| `link_rate_bps` | 1e6 | the link's `data rate`, with both transceiver channels' own rate left unspecified so the link's applies |
| `prop_delay_s` | 2e-3 | the link's `delay`, in **seconds** (a point-to-point link's delay is a time; a bus link's is per metre). Not `Distance Based`, which would make the nodes' 100 m separation the delay instead |
| `packet_bits` | 1000 | the generator's `Packet Size`, `constant (1000)`, in **bits** |
| `interval_s` | 0.01 | the generator's `Packet Interarrival Time`, `constant (0.01)`, in seconds |
| source start | `interval_s` = 0.01 | the generator's `Start Time`, 0.01 (its default is 10.0, which would have put the first packet inside the window) |
| source stop | never | `Stop Time` = `Infinity` |
| `pairs` | 1 | one link. `pairs > 1` builds independent copies and exists for the determinism test, which needs something the partitioner can cut; the captured operating point is one pair |
| bit errors | none | `ber` 0, the zero-error error and error-correction stages, no collision or closure stage |
| the reverse direction | r1's own source pushed out of the run (`src.interval = duration * 1000`, `src.count = 1`) | r1's generator has `Start Time` = `Infinity` |

The last row is a choice worth naming: the reverse direction is left *present and idle* rather than
absent, on both sides, so that "nothing came back" is a measurement and not an absence. See
"What is not compared, and why".

## How the reference-side statistic names were settled

`Traffic Sink.End-to-End Delay (seconds)` was already attested: the installed sink process model
registers it verbatim, locally and globally, as `op_sim_time()` minus the packet's creation time -
which for this scenario is exactly transmission plus propagation.

The link's throughput was not. The case shipped with an *unverified* pattern and a comment claiming
the direction suffix is spelled `->` with no space, "everywhere it is registered in the installed
standard models". That claim was wrong twice over: a link statistic is the kernel's and is
registered in **no** model of the installed library (there is not one `.lk.m` in it, and the
installed point-to-point link model's own text contains no statistic names either), and the one
arrow that does appear in a model - in an IP statistic - is ` -->`, with a leading space.

So it was measured. Ten candidate spellings went into one probe file and the scenario was run with
the batch runner's probe-mismatch warnings enabled, which names every probe it cannot bind and why:

| group + statistic (+ channel) | outcome |
|---|---|
| `point-to-point` + `throughput (bits/sec) -->` | **accepted** |
| `point-to-point` + `throughput (bits/sec) <--` | **accepted** |
| `point-to-point` + `throughput (bits/sec)`, no suffix | rejected - a duplex link's split statistics cannot sit on a transmitter |
| `point-to-point` + `throughput (bits/sec)  -->`, two spaces | rejected - invalid statistic name |
| `point-to-point` + `throughput (bits/sec) ->` | rejected - invalid statistic name |
| unsuffixed statistic on channel `channel [0] -->` | rejected - the same split-statistics message |
| group `pt`, group `point to point` | rejected - invalid statistic for the object |
| `point-to-point` + `utilization -->`, `throughput (packets/sec) -->`, `queuing delay (sec) -->` | **accepted** |

The summary export of the accepted run then prints the composed hierarchical name, which is what a
pattern has to match:

```
net.l1 [0].point-to-point.throughput (bits/sec) -->
```

Two things in that name are not where a reader would guess. The **channel index belongs to the
link component** (`l1 [0]`, not `l1` with the channel somewhere else), and the **direction arrow is
appended to the whole name, after the statistic** - the export's own `Statistic` column reads
`point-to-point.throughput (bits/sec)` with no arrow at all. Our side composes the same string
differently (the suffix is part of the registered name) and the two agree, which is the only thing
that matters for the comparison.

This is worth generalising, because it is the second time a pattern has been written from reading
sources instead of from an export: **the only reliable procedure is to export the `-vector_header`
summary of one run first and read the names out of it.** Nothing else settles a kernel-registered
name.

## The window, and why it is offset by 5 ms

The capture measured where each series is written:

| series | write instants |
|---|---|
| the link's `throughput`/`utilization`, reference | `k * 10 ms` (transmission start) and `k * 10 ms + 1 ms` (its end) |
| the link's `throughput`, ours | `k * 10 ms + 1 ms` only |
| the link's `utilization`, ours | `k * 10 ms` and `k * 10 ms + 1 ms` |
| the sink's delay, both | `k * 10 ms + 3 ms` (delivery) |
| the generator's sent rate, both | `k * 10 ms` |

The case's window used to be `[10, 100)`. **Both** of those edges sat exactly on a write instant of
three of the six series. That is the hazard `sim/docs/validation.md` section 8 step 4 was written
for: the reference carries each absolute instant as a double and 25.6 % of measured write instants
drift more than half a picosecond early, so a sample on the edge lands inside the window on one
side and outside it on the other, and the difference is one whole packet - 11 bits/s of 100000, a
1.1e-4 relative error against a 1e-9 band. It never fired here only because the statistic the case
compared is written 1 ms late on our side.

The window is now `[10.005, 100.005)`. Both edges moved together, so the window is still a whole
number of source intervals and every closed form is unchanged; the nearest write instant of any
series is now 2 ms away, which is eleven orders of magnitude more than the drift. The run length
moved with it, to 100.005 s, which is also what the reference was run for - `meta case-duration`
records it and the comparison refuses a file whose duration does not reach the case's.

## The seed list

The ten seeds are the first ten four-digit decimal blocks of pi:

```
1415 9265 3589 7932 3846 2643 3832 7950 2884 1971
```

This is the construction `rip-convergence` uses for its sixty, and it is used here for the reason
`ValidationCase::validate()` enforces it: the reference simulator's first draw is affine in the
seed, so an arithmetic seed list makes the first draws a rank-1 lattice rather than ten independent
replications (`sim/docs/validation.md` section 12.1). The case previously used `1, 2, 3`.

Nothing in *this* scenario draws a random number, so the list cannot matter here - and that is a
measurement, not an assumption: all ten reference runs execute **60,005 events** and the exported
series are **byte-identical across the whole seed list**, and our own side's ten runs produce
identical numbers too (`stddev == 0` on every comparison, which the end-to-end test checks). The
sampled list is still the right one to ship: a seed list that would have to be rewritten the day a
draw appears is not worth the three characters it saves, and the lattice gate refuses the
arithmetic one for a case with a reference scenario unless the case argues its way out in
`seeds_arithmetic_ok`, which would be an argument about a hypothetical.

## The reference scenario, and how it is rebuilt

`nlptp.em.x NLPTP-link1 1e6 2e-3 1000 0.01 0.01` writes a link model, two node models, the network
and the probe list, all named from the same base. The full recipe, with the API calls, is in the
README beside the generator; what matters here is the three things that had to be worked around,
because each of them is a property of the installation and each will be met again.

1. **The installed point-to-point link model cannot be used in a scenario this small.** It
   declares the whole routing/MPLS/background-utilisation package set, and a scenario whose only
   other models are two tiny node models of ours has nothing that provides those symbols: the
   object repository fails to link with 67 unresolved externals. The code generator does not emit
   a model's package list, so it cannot be stripped by reading the model and writing it back. The
   link model is therefore built from scratch, which carries no package list at all.
2. **Its pipeline stages are still the installation's own**, which is what makes the comparison a
   comparison: the transmission-delay stage divides the packet's total size by the transmitting
   channel's data rate, and the propagation-delay stage uses the link's own `delay` attribute.
   Both were read out of the installed stage sources. The propagation stage's distance-based
   branch - which this scenario never takes, because the delay is set explicitly - calls a support
   function from a package the from-scratch model no longer declares, and the package list is not
   reachable through the model-access API at all (fifteen plausible attribute names, all refused).
   The way through is the *network* model's external file set, which can name the support file.
   The stage itself is unmodified.
3. **A generator's parameters are attributes of the module, not of the node model.** Setting them
   as node-model attribute assignments is accepted without a word and stored nowhere; the run then
   uses the process model's defaults, one 1024-bit packet per second from t = 10 s, which is 64
   events in a 15 s run instead of 1500 packets and produces no diagnostic of any kind. They have
   to be declared on the module object first, with a properties object whose data type matches the
   process model's own definition, or the value is discarded in silence as well. This is the same
   family of trap as the promoted-attribute mismatch the UDP case hit, and it is the reason this
   case's parameters are fixed *inside* the node model rather than promoted to the node.

The capture is one batch submitted to the VM in a single round trip
(`nlptp_capture.sh run`, then `stage`, then `netlab-validate parse-export`), because the VM is a
single-threaded resource shared with the other agents; the per-step script
`sim/tools/opnet/fetch_reference.sh` remains the reference implementation and the staging files
carry exactly the provenance block it writes.

## What stopped being "not compared": the link's queuing delay (2026-12-12)

This case opened issue **N-V2** and for two days did not compare
`point-to-point.queuing delay (sec) -->`, because the two sides measured different quantities
under that name: the reference's is the wait **plus the transmitted packet's own transmission
time**, written at that packet's last bit, and ours was the wait alone, written when transmission
began. At this operating point the queue is never occupied, so theirs was exactly 1 ms (the
transmission time of a 1000-bit packet at 1 Mbit/s) and ours was exactly 0.

Which definition this project keeps was a DECISION and not a measurement - but the decision could
not be taken from this case's data, because at an operating point with an empty queue and a fixed
packet size "wait + this packet's transmission time" and "wait + the previous packet's" are the
same number. A loaded point with a random packet size was built for the purpose (`NLQ8-load`,
generated from this case's own `nlptp.em.c` by `mk_nlptpq.py` so the two cannot drift apart, rho =
0.8, two seeds, 30 406 transmitted packets) and separated the candidates: the reference's sample
matches "wait + **this** packet's transmission time" to 1.8e-15 s, the alternative is wrong by up
to 1.24e-3 s, and the write instant is that packet's last bit to 0 s exactly.

The project adopted the reference's definition on 2026-12-12 - the default answer for a 1:1
rebuild, and nothing in the tree argued against it - and the statistic is now **compared here**,
under `mean` and `max`. The case went from seven statistics to nine and the suite gate from 139 to
141. `sim/docs/netmodel.md` issue N-V2 has the whole argument, the search for dependents and the
before-and-after of the series shape.

Two things about the comparison are worth stating in the case's own terms:

* **At this operating point the number is the pure service term**, because the wait is zero on
  every packet. That is the right thing for this case to assert and not a weakness: the service
  term is the whole of what the two sides used to disagree about, and a case with an occupied
  queue would mix it with the wait. The case that separates the candidates is the loaded scenario
  above, which is a measurement rig outside this repository rather than a shipped case.
* **The band is 3e-14 s, which is the case's end-to-end delay band, derived the same way.** The
  reference forms this statistic as the difference of two absolute simulation times held as
  doubles, so the difference of the two window means is bounded by `2 * ulp(100.005) = 2.9e-14 s`.
  Ours is a difference of two int64 picosecond instants and contributes nothing to the bound,
  which is why it is the reference's error alone rather than twice it. Nothing about the band is
  statistical and nothing about it was chosen after seeing the measurement.

## What is not compared, and why

* **The reverse direction.** On the reference side `net.l1 [0].point-to-point.throughput (bits/sec)
  <--` holds exactly one sample, a 0 at t = 0, and `net.s1.sink.Traffic Sink.Traffic Received
  (packets/sec)` - s1's own sink - is registered and **never written at all**. On ours the reverse
  direction has no samples either. Both sides therefore agree that nothing came back, but the
  agreement cannot be a *comparison*: a reduction over a window with no samples in it is an error
  on our side and must stay one ("`mean` of an empty window is an error, never a silent zero"), so
  a compared statistic here would be an error against an error. It is recorded as evidence
  instead.
* **`count`, `mean` and `time-average` of the link's throughput series.** They are not comparable,
  because the two sides write that series differently - issue **N-V1** in `sim/docs/netmodel.md`.
  The case compares `sum/time`, which the difference cannot reach, and the window is built so that
  it cannot reach that either.
* **The bits/sec forms of the sink and generator rates.** The reference registers
  `Traffic Received (bits/sec)` and `Traffic Sent (bits/sec)` and our behaviours register only the
  packets/sec forms. The packet rates are compared, and the bit rate is compared on the link,
  which is where the packet size enters the result; adding the bits/sec forms to our behaviours
  would be a netmodel change made to serve a comparison, which is the wrong order.

## The nine numbers, and the verdict

Ten seeds on each side, the same list in the same order, so the samples are paired; window
`[10.005, 100.005)` s; the reference side through `-probe NLPTP-link1` with no simulation
attribute at all, because this scenario has no routing protocol, no application and no default
that reaches a compared number.

| statistic | reduction | theory | them | us | difference | band | verdict |
|---|---|---|---|---|---|---|---|
| `l1` `point-to-point.throughput (bits/sec) -->` | sum/time | 100000 | 100000 | 100000 | 0 | 1e-4 | pass |
| `l1` `point-to-point.throughput (packets/sec) -->` | sum/time | 100 | 100 | 100 | 0 | 1e-6 | pass |
| `l1` `point-to-point.utilization -->` | time-average | 10 | 10.000000000012609 | 10.000000000001512 | -1.1097e-11 | 1e-6 | pass |
| `l1` `point-to-point.queuing delay (sec) -->` | mean | 0.001 | 0.001000000000001262 | 0.0010000000000000501 | -1.2119e-15 s | 3e-14 s | pass |
| `l1` `point-to-point.queuing delay (sec) -->` | max | 0.001 | 0.00100000000000477 | 0.001 | -4.7701e-15 s | 3e-14 s | pass |
| `r1.sink` `Traffic Sink.End-to-End Delay (seconds)` | mean | 0.003 | 0.0030000000000001133 | 0.003000000000000101 | -1.2143e-17 s | 3e-14 s | pass |
| `r1.sink` `Traffic Sink.End-to-End Delay (seconds)` | max | 0.003 | 0.00300000000000011 | 0.003 | -1.0972e-16 s | 3e-14 s | pass |
| `r1.sink` `Traffic Sink.Traffic Received (packets/sec)` | sum/time | 100 | 100 | 100 | 0 | 1e-6 | pass |
| `s1.src` `Traffic Source.Traffic Sent (packets/sec)` | sum/time | 100 | 100 | 100 | 0 | 1e-6 | pass |

`theory` is the closed form, `them` the capture, `us` what our own simulator prints
(`netlab-validate run-stats ptp-link-throughput-delay --seed 1415`, over the same window);
`difference` is ours minus theirs, which is what the harness reports. Every statistic has a closed
form, so `meta no-closed-form` is empty and `no_closed_form()` has no entry for this case -
`tests/test_cases.cpp` recomputes all seven from the case's own parameters, independently of both
reference files.

`summary: 9 pass, 0 fail, 0 inconclusive, 0 without reference, 0 error`.

**Four of the nine are exactly equal as doubles on both sides.** That is not luck: each is a sum
of identical integers divided by the same window length, and 9e6, 9000 and 90 are all exact in
binary.

### How many independent quantities are really compared: five, not nine

* the link's bit rate and its packet rate are the same 9000 transmissions counted twice, once
  weighted by 1000 bits. They differ only if the packet size differs, which is worth one of the
  two;
* the sink's delivered packet rate is the same 9000 packets a third time, at the other end of the
  link. It adds the claim that nothing was lost, duplicated or reordered on the way, which neither
  link statistic can make;
* the generator's offered packet rate is the fourth count, before the link. Together with the
  delivered rate it is the losslessness statement; on its own it is the control that says the two
  scenarios are driven identically;
* the utilization is the only compared number that depends on the link's **data rate**. The three
  packet counts would be unchanged by a link ten times faster or slower; the utilization would move
  by the same factor. It is therefore the only direct test of the transmission-delay stage, and the
  reason it is in the list;
* the two delay reductions are the propagation stage plus the transmission stage again, in
  absolute time rather than as a fraction. The mean and the max are the same number here because
  every sample is the same; they are both compared so that a *future* difference in one packet
  cannot hide in the mean.
* the two queuing-delay reductions are the fifth thing, and the one the end-to-end delay cannot
  make on its own: the transmission time **alone**, with no propagation term in it. The
  end-to-end delay is their sum, so two compensating errors - a transmission time too long and a
  propagation delay too short - pass it and fail this. They are also, and mainly, the statement
  that the two sides now mean the same thing by `queuing delay`, which is what issue N-V2 decided.

So the case tests five things: the packet count, the losslessness, the data rate, the transmission
time on its own and the end-to-end time. The redundant comparisons are kept because each would
move under a different kind of defect, and a redundancy that costs nothing is cheap insurance.

### The bands, argued

* **The two rates and the two packet-rate controls**: `absolute = 1e-6, relative = 1e-9`, i.e. an
  effective 1e-4 bits/s on a 100000 bits/s number and 1e-6 on a 100 packets/s one. Both sides are
  exactly equal, so any band would do; these are the suite's standing numerical bands for a rate
  whose sum is exact in binary, and the measured difference of 0 is what justifies keeping them
  that tight.
* **The two queuing-delay reductions**: `absolute = 3e-14` s, the end-to-end delay's band and
  the end-to-end delay's derivation - `2 * ulp(100.005) = 2.9e-14 s` bounds the difference of two
  window means formed from absolute simulation times held as doubles. Ours is a difference of two
  int64 picosecond instants and contributes nothing, so the bound is theirs alone rather than
  twice it. The measured differences are -1.2119e-15 s and -4.7701e-15 s, six and a half times
  inside the band, and nothing about the band was chosen after seeing them.
* **The utilization**: `absolute = 1e-6` percentage points, no relative term. The measured
  difference is 1.11e-11, which comes from the two sides' time grids and nothing else - ours lands
  every instant on the picosecond grid and converts once, theirs carries each absolute instant as
  a double, and a time average integrates those instants rather than reducing them one at a time.
  The band sits about 900x above that noise and about 1000x **below** the smallest difference that
  could mean anything: one packet's worth of busy time is 1 ms in 90 s, which is 1.11e-3
  percentage points. A band between the noise and the smallest real effect, by three orders either
  way.
* **The two delays**: `absolute = 3e-14` s, no relative term, and it is the arithmetic rather than
  the margin the capture happened to leave. Both sides form a delay as the difference of two
  absolute simulation times held as doubles, so one sample carries up to `ulp(t)` of rounding and
  the difference of two window means at most `2 * ulp(duration_s)` = 2.9e-14 s for a 100.005 s
  run. `tests/test_cases.cpp` pins this against the case's own `duration_s`, so lengthening the run
  without widening the band is a build failure. There is deliberately no relative term: the noise
  is `ulp(TIME)` and has nothing to do with how big the delay is.

The measured differences are 1.2e-17 s and 1.1e-16 s - three orders inside the band - and they have
the shape the band was sized for. Our own mean, 0.003000000000000101, is **larger than our own
max**, 0.003, which looks wrong and is not: every one of our 9000 samples is the same double, and
summing 9000 of them drifts the sum by 9.1e-13, which is 1.0e-16 in the mean. The reference's
samples are not all one double - its minimum over the run is 1.7e-15 s below 3 ms and its maximum
1.1e-16 s above - which is the same double-grid artefact seen from the other side.

### Determinism

Both sides are deterministic, and that is measured rather than asserted:

* the reference executes **60,005 events in every one of the ten runs**, and the six exported
  series are byte-identical across the whole seed list;
* our side reports `sd = 0` on every one of the seven comparisons over the same ten seeds, and the
  case runs on 2 partitions and 2 threads in the suite, so the gate exercises the parallel engine;
  `netlab-validate determinism` checks seven partition/thread configurations, and the four-pair
  variant of this case is what gives the partitioner something real to cut.

### What agrees beyond the reduced numbers

The series were compared in shape, not only in their reductions:

* the sink's delay series carries one sample per packet at `k * 10 ms + 3 ms` on both sides, with
  the same count (10000 over the run, 9000 in the window);
* the link's `utilization` carries 100 at each transmission start and 0 at each end on both sides,
  at the same instants;
* the link's `throughput` does **not** have the same shape - see issue N-V1 - and the capture is
  what measured that;
* the reference's local vectors each begin with one row at `t = 0` (0 for a *link channel's* rate,
  `Undefined` for a delay and for every statistic a model writes) and end with a `Vector end`
  terminator at `t = duration`; the declared `Number of values` counts both, which is why a
  10000-packet run declares 20002 values for a rate. The harness's export parser already knew this
  from earlier cases and the counts above are after it has dropped them. **Since 2026-12-12 our
  side writes that opening row too** - the rule was measured and implemented, `sim/docs/validation.md`
  section 22 - so our rate vector is 20001 rows against their 20002, the one remaining row being the
  converter's terminator, which is not a sample. No number in the table above moved: the window is
  `[10.005, 100.005)` and the row is at `t = 0`.
