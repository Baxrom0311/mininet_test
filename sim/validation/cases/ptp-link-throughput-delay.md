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

## What is not compared, and why

* **`point-to-point.queuing delay (sec)`.** The reference's is 1 ms at this operating point - the
  transmission time of a 1000-bit packet at 1 Mbit/s - and ours is 0, because ours is the waiting
  time alone and theirs includes the service time. Two different definitions are not a
  disagreement, so the case does not compare them; the statistic is collected on the reference
  side so the measurement is reproducible, and the difference is written up as issue **N-V2** in
  `sim/docs/netmodel.md`. Settling which definition we keep needs a loaded operating point, which
  this case deliberately does not reach.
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
