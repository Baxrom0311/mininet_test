# Validation: how we make the 1:1 claim checkable

Module: `sim/modules/validate` (library `netlab_validate`, CLI `netlab-validate`, namespace
`netlab::validate`). Reference data: `sim/validation/reference/`. Reference-simulator scripts:
`sim/tools/opnet/`.

This is the backbone of the project's claim. "Functionally identical to OPNET Modeler 14.5" is not
a statement about source code; it is a statement about *numbers*. This module makes that statement
falsifiable: it defines comparisons as data, runs them, and prints a verdict that a reviewer can
disagree with.

---

## 1. Why a single run proves nothing

Two simulators that implement exactly the same model produce different numbers from the same seed,
because the seed drives a different random-number generator. Comparing one run of ours with one run
of theirs is meaningless - it measures the generators, not the models.

What *is* comparable is the **distribution of a per-run statistic over independent replications**.
So every case is run for a list of seeds; each run is reduced to one number; and the resulting
sample of per-seed numbers is what gets compared. The reference side is reduced in exactly the same
way, from the same measurement window, with the same arithmetic.

Three consequences shape the whole design:

* **A case needs several seeds** - and so does the reference. `ValidationCase::validate()` refuses a
  ready case with fewer than two, and the shipped ones use 3 (for a deterministic model) to 20. The
  same rule binds the other side: `build_reference` refuses to write a reference from fewer than two
  runs with distinct seeds, `load_reference_bundle` refuses a captured entry that carries one
  sample, and a comparison against a single replication is `inconclusive` whatever the numbers are
  (section 2). Nothing in the harness can turn one run of the reference simulator into a verdict.
* **A warm-up must be discarded.** The measurement window is `[warmup_s, duration_s)`; every
  reduction that divides by time divides by that window's length. It is half-open at the top on
  purpose: closed at both ends, a series aligned to a window edge (a periodic source whose
  warm-up is a multiple of its interval) holds one sample too many over a window of length
  `duration - warmup`, and every rate comes out high by 1/n. `last` and `time-average` are about
  the *level* of the signal at the closing instant rather than about the sample set, so they do
  look at a sample sitting exactly on `duration`.
* **A number must be reproducible.** Each run writes a results run directory and the harness reads
  the statistic back out of it, so what is compared is exactly what the simulator recorded.

## 2. The two tests, and why both are needed

For each statistic the harness runs **two** tests on the per-seed numbers.

**The difference test** - Welch's two-sample t-test (unequal variances, Welch-Satterthwaite degrees
of freedom) against the reference sample, or a one-sample t-test against a closed-form value. It
answers *"are the means distinguishable?"*

**The equivalence test** - TOST, two one-sided tests against a declared equivalence band ±Δ:

```
H0(lower): mean difference ≤ -Δ      t_lower = (d + Δ) / se     p_lower = 1 - T(t_lower, df)
H0(upper): mean difference ≥ +Δ      t_upper = (d - Δ) / se     p_upper =     T(t_upper, df)
p_TOST = max(p_lower, p_upper)
```

It answers *"are the means provably within Δ of each other?"*

Neither test alone can carry the claim:

* **Failing to reject the difference test is not evidence of agreement.** It happens whenever there
  are too few seeds, and it is the single most common way a validation harness fools its author. A
  harness built on `p > 0.05 ⇒ agreement` would report success on pure noise; the calibration test
  in `tests/test_stats.cpp` measures exactly that rate (it fires in about 5% of trials even when
  the two sides are identical, which is the point).
* **Rejecting the difference test is not evidence of disagreement that matters.** With enough seeds
  any implementation difference of 0.01% becomes statistically significant. A 1:1 claim has to be
  about magnitudes, not about significance.

So the verdict is driven by the *equivalence* test, and the difference test only decides between
"different" and "don't know":

| condition | verdict |
|---|---|
| either side carries a single replication | **inconclusive** - naming the side; no test has any meaning |
| both sides deterministic (n ≥ 2, zero variance) | the exact check \|d\| ≤ Δ: **pass** or **fail** |
| `p_TOST < α` | **pass** - equivalent within the band at this confidence level |
| `p_difference < α` **and** \|d\| > Δ | **fail** - significantly different and outside the band |
| otherwise | **inconclusive** - more seeds, or a wider band, or a real but small difference |
| no reference number for this statistic | **no-reference** |
| the statistic could not be measured | **error** - with the reason in the note |

`α = 1 - level`, `level` is per case and is 0.95 everywhere today.

**The equivalence band is part of the case definition, not of the comparison code.** It is declared
as `max(absolute, relative × |reference|)` and every statistic must declare one, otherwise the case
can never reach a positive verdict (and `validate()` refuses it). Choosing a band is a modelling
judgement and belongs in review: it says how close "the same" means for *this* quantity. A purely
relative band collapses to nothing when the reference value is zero; that is reported as
inconclusive with the advice to add an absolute floor, never as a failure.

**Degenerate samples.** No test is defined when a sample has no spread - and there are two very
different reasons for that, which must not share a verdict:

* *Both sides are deterministic*: n ≥ 2 replications on each side, every one the same number. Then
  the exact check `|d| ≤ Δ` is the right answer and carries full confidence. The point-to-point
  case lives here, with bands of 1e-9 (numerical noise, not statistics).
* *A side carries a single replication.* Then nothing at all is known about its spread, and the
  exact check would turn one run of a random process into a confident pass or fail. The verdict is
  `inconclusive` with a note naming the side. This matters because it is reachable: a captured
  reference is written one run per seed, and before this rule a 20-seed sample of ours whose spread
  was twice the band came out `pass` against one reference run of 100.0 and `fail` against one
  reference run of 130.0.

### Measured error rates

`tests/test_stats.cpp` drives the rule with synthetic normal data whose true answer is known, from
our own generator with fixed seeds, so the numbers below are exact and reproducible, not "usually
about right":

| situation | seeds | result |
|---|---|---|
| identical means, sd = 2% of the mean, band 5% | 20 | 0 false failures in 1000 trials, >95% pass |
| true difference 15%, band 5% | 20 | >99% fail, 0 passes |
| true difference 3× the band | 20 | ≤5% false equivalence (bounded by α) |
| identical means, sd as wide as the band | 3 | <25% pass, ≤5% false fail, the rest inconclusive |

The last row is the honest cost of too few replications and is why no ready case uses fewer than
three seeds, and no *stochastic* case fewer than twelve.

## 3. From a run to a number: reductions

A case names statistics by the owner and name the results run directory stores, plus a **reduction**
that turns the sample series into one number over the measurement window:

| reduction | meaning |
|---|---|
| `mean` | arithmetic mean of the sample values in the window |
| `time-average` | time-weighted average of the piecewise-constant signal (level before the window carried in, 0 if none) |
| `sum-per-time` | sum of the values divided by the window length (the kernel's "sum/time") |
| `count-per-time` | number of samples divided by the window length |
| `sum`, `count`, `last`, `min`, `max` | as named |

A statistic key is written `owner|name|reduction`, e.g.
`srv.sink|Traffic Sink.End-to-End Delay (seconds)|mean`.

Most numbers come straight out of the run directory. A few cannot: the mean number of packets in
the system, for instance, is the difference of two counting processes that live in different
modules, so no single statistic carries it. A runner may compute such a quantity itself and hand it
over in `RunOutcome::derived`, keyed by the same statistic key; the case marks that statistic
`derived` and its `comment` must say how it is built. A derived number keeps its analytic reference
and is skipped by the capture step, because it has no one-to-one counterpart to export.

**Only a statistic the case marks `derived` may be substituted.** The declaration is the contract,
and it is checked in both directions: a derived target the runner did not fill is an error naming
it, and a value handed over for a target the case does *not* mark derived is refused. Otherwise a
runner could put any number into the report and it would be presented as a measurement with a
verdict, which is the one thing this module must never do. (A runner may still record extra derived
keys that are not case statistics at all - the bus runner records the offered load it was asked for
- and those are ignored by the comparison.)

**One unmeasurable number costs its own comparison and nothing else.** Measurement is per statistic:
the statistic that could not be read becomes `error` carrying the reason, every other statistic of
the case still compares, the full report is still rendered and the exit status is 1.

Reductions are the bridge to the reference simulator: its own analysis tool can produce the same
quantities for the same window, so our number and its number mean the same thing. A reduction that
has nothing to work with (`mean` of an empty window) is an **error**, never a silent zero -
otherwise a missing statistic would quietly validate as 0.

## 4. The reference numbers

`sim/validation/reference/<case>/{analytic,opnet}.ref`, a line-oriented text format:

```
version 1
case     mm1-queue
source   analytic
meta     derivation Closed form for M/M/1 in steady state. ...
value    "srv.sink|Traffic Sink.End-to-End Delay (seconds)|mean" 0.42766666666666669
sample   "srv.sink|...|mean" 1001 0.4312
```

* `value` is a single reference number; `sample` is one number per seed, which is what allows the
  two-sample test. `opnet.ref` wins over `analytic.ref` for any statistic it contains, so a case
  moves from "validated against theory" to "validated against the reference simulator" by adding
  one file and changing nothing else.
* `meta` lines are the **provenance** and are mandatory in review: an analytic file states the
  derivation and the caveats of its closed form, a captured file states the scenario, the converter
  command, the window and the date.
* **What the format refuses.** A repeated `(statistic, seed)` - which would count one replication
  twice and shrink the standard error by sqrt(2) with no new run behind it - and a second `value`
  line for one statistic are parse errors. A captured entry with exactly one sample, and an
  analytic entry that carries samples but no `value` (those samples would be silently ignored by
  the comparison path, because samples are only used from a captured reference), are refused when
  the bundle is loaded.
* The format is line oriented on purpose: it diffs cleanly, needs no third-party parser, and a
  reference update is auditable in a pull request. The writer is canonical (sorted keys, `%.17g`
  numbers), so regenerating an unchanged file produces no diff - a test asserts that for every
  shipped file.
* **Clean-room:** nothing in that tree may be a file of the reference simulator. Only numbers we
  measured, with a header saying how. Staging text from the export scripts is intermediate and is
  not checked in.

A second test (`tests/test_cases.cpp`) recomputes every shipped analytic number from the case's own
parameters, independently of the file, so a hand-edited reference cannot drift away from its stated
derivation.

## 5. The reference simulator's side

The real OPNET Modeler 14.5 runs in a Windows VM on the build host, driven from Linux by
`winrun '<cmd.exe command>' [timeout]`, which drops a batch file into a shared folder that a poller
inside the VM executes. Everything we need is therefore a command string, and the whole OPNET side
is three shell scripts in `sim/tools/opnet/`.

Facts established by reading the batch tools' own built-in preference help on the real installation
(`-help`; these are the facts this module is built on, recorded here because no module doc covered
them before):

| tool | what we use |
|---|---|
| `op_runsim` | the batch runner. Required preference `net_name` (`<project>-<scenario>`); `duration` (default 1000 s), `seed` (default 128), `kernel_type` (`development`/`optimized`), `ov_file`, `ot_file`, `log_file`, `probe_start_time`/`probe_stop_time`, `noprompt`. Unknown `-name value` pairs become model preferences. Without `net_name` it aborts. There is **no** sweep flag: a seed list has to be a loop over `op_runsim`, so `fetch_reference.sh` runs exactly one seed and `capture_reference()` loops over the case's seed list. **It records nothing unless it is told to:** `probe` (default `""`) collects the vectors of the probes set in a Probe Tool file (`.pb.m`), and `record_gstats` (default `FALSE`) records every global statistic regardless of probes. With neither, a full-length run produces an empty result container and the conversion step fails at the very end - so a case declares one of the two (`opnet_probe` or `opnet_record_gstats`), `capture_reference()` refuses a case that declares neither, and the staging file records which was used in `#@selection`. |
| `op_cvov` | output vectors → **tab-separated** text. Required: `m` (base **names**, not file names: a name *including* `-DES-<run#>` selects one run, a name without it matches every run of that base - so `fetch_reference.sh` passes the base name with no `.ov` extension, which also picks up the `-DES-<n>` suffix the runner appends) and `output_file_path`. `-vector_data` with `vector_data_format` emits the series; `-vector_header` with `vector_header_format` emits one summary row per statistic. `-vector_patterns` restricts the output to matching hierarchical names, with `*` for one item and a leading or trailing `...` for any prefix/suffix; it is a `<string list>` preference, so all the patterns go into **one comma-separated value** - a repeated `-vector_patterns p` pair is a second assignment of the same preference and only the last pattern would survive. `-vector_min_time`/`-vector_max_time` clip the window; `time_precision`/`data_precision` default to 12 decimal digits and, MEASURED 2026-12-10, take effect on both the series and the summary export (17 significant digits at 17). `-scalar` extracts scalar information. |
| `op_cvos` | the separate scalar container ↔ editable text (`-to_text`, `-from_text`, `-sort_key`). **Not reachable from a batch run:** no batch tool has an `os_file` or `scalar_file` preference, and `op_runsim`'s own help describes scalars as being recorded "in the .ov file". The `.os` container is a product of the GUI's scalar collection. The batch route to scalars is therefore `op_cvov -scalar`, which is what `fetch_reference.sh` uses for its `scalar_text` mode. |

The two column-format strings of `op_cvov` do **not** share a vocabulary, and the parser checks each
against its own set (`is_known_format_letter` takes the mode):

| format string | letters |
|---|---|
| `vector_data_format` (default `"HOSRFdha#"`) - which rows to generate per statistic before the time/data portion | `H` hierarchical name, `O` object name, `S` statistic name, `R` report, `F` file name, `d` date, `h` time of day, `a` annotation, `#` element count |
| `vector_header_format` (default `"HOSRFdha#tTnM[]e-vs"`) - which columns to generate per statistic header entry *after the file name* | the nine above, plus `t` min time, `T` max time, `m` min value, `M` max value, `[` first value, `]` last value, `e` expected value, `-` sample mean, `v` variance, `s` standard deviation, and a space for a filler column. The help qualifies `F` as "file name, required to display the following elements", so a header format that asks for numeric columns without `F` is refused |

The `vector_header` summary therefore already carries the count, mean, variance and standard
deviation per statistic, which is most of what a comparison needs - **but those columns summarise
the whole file, not the measurement window, and none of the reductions is window-independent.**
(For mm1-queue, with a 200 s warm-up of a 2000 s run, a whole-run sample mean still contains the
transient the case deliberately discards, and count and sum are off by the warm-up's share, about
10%.) So a summary export is a window reference only once the *export itself* has been clipped:
`fetch_reference.sh` passes `-vector_min_time <warmup>` and `-vector_max_time <duration>` for the
summary and scalar modes and declares the interval as `#@window`, and `build_reference` requires
that declaration to equal the case's window, refuses a summary export with no declaration for any
case with a warm-up, and refuses a series export clipped to *less* than the window. The series
export is deliberately **not** clipped: the harness reduces it itself and needs the sample before
the window start to carry the level into a time average. One residual difference is recorded rather
than papered over: the converter's clip is documented as "don't report data before/after that
time", i.e. closed at both ends, while our window is half-open at the top, so a sample at exactly
`duration` would be in their set and not in ours. For the stochastic cases that is a measure-zero
event; for a periodic series it is the 1/n bias of section 1 and the reason to prefer the series
export.

Two details worth knowing, both handled by the parser: the help text prints the min-value letter as
`m` in the legend but as `n` in the default header format, so both are accepted; and `H`, `O` and
`S` are only printed for the first file of a multi-file export, so an empty cell repeats the
previous row's value.

### The capture procedure

```sh
export NETLAB_OPNET_TOOLS=$PWD/sim/tools/opnet
netlab-validate probe-vm                     # is the VM there at all?
netlab-validate capture-reference mm1-queue  # run the seed list, export, parse, write opnet.ref
```

Two commands make the step before that cheap, which is where the work actually is - finding out what
the two sides record, instead of guessing names:

```sh
netlab-validate inspect-export <staging file>...   # what the reference recorded, per statistic
netlab-validate run-stats <case>                   # what ours records, with every reduction
# and, for staging files that have no case yet:
netlab-validate parse-export --map '<pattern>=<owner>|<name>|<reduction>' \
                             --window <a>:<b> --out <file> <staging file>...
```

`capture-reference` runs `fetch_reference.sh` once per seed. Each invocation runs the scenario,
converts the result container to text inside the VM, and writes a **staging file**: the converter's
output, unmodified, behind a provenance block of ours that records the exact command and - crucially
- the column-format string the converter was given (`#@format`), how the run was told to record
statistics at all (`#@selection`: `probe=<file>` or `gstats`), the `-duration` the run was given
(`#@duration`) and, for a summary or scalar export, the interval it was clipped to (`#@window`).
So the parser never has to guess a layout and a reviewer can see what produced each number.

`#@duration` is the one field the numbers themselves cannot stand in for, and it was added on
2026-12-10 after the `ospf-convergence` review: a reference run given a shorter duration than the
case's fills only part of the measurement window, and the samples that should be in the rest are
*absent*, not marked, so the series parses, reduces and compares exactly like a complete one.
`parse-export` and `capture-reference` refuse a staging file whose declared duration is not the
case's, one that ends before the window closes, and a set of runs of differing lengths
(`check_export_run_duration`). Staging files written before the field existed are accepted, and
`parse-export` says how many of them could not be checked.
Parsing is then a separate, offline step (`netlab-validate parse-export`), which means a staging
file can be re-parsed after a parser fix without touching the VM again.

`NETLAB_DRY_RUN=1` makes both scripts print their batch commands instead of running them; that is
how the command construction is tested without a VM.

### When the VM is not there

It usually is not: the poller inside the VM has to be running, and the VM is shared. The contract is
*never hang, never guess*. `probe_vm` checks the scripts, the helper, the shared folder and the
poller separately, each with a bounded timeout, and reports which one is missing together with what
to do about it. `run_command` holds up the same contract on the process plumbing: the child's argv
array is built before `fork()` (between fork and exec a child may not touch the allocator, and this
process runs simulator worker threads), and the child is killed on *every* way of leaving the read
loop except a real end-of-file - a timeout, an error on the pipe, the 8 MiB output cap - so the
`waitpid` that follows can never wait for a process that will not exit. `CommandResult::abnormal`
says which of those happened, so a flooding converter is not reported as a silent VM. Nothing else in the harness depends on the VM: a case with no captured numbers is
compared against its analytic ground truth, every such comparison is marked `analytic` in the
report, and the case carries a warning line saying so.

**Status: the scripts have now been run against the real simulator** (section 12). Four things in
this section were wrong and are corrected there and in the scripts:

* `-ov_file` is a result-set **name** resolved against the model directory, not a path. Given a path
  the run completes and writes no container at all, and the conversion then fails with "Unable to
  find .ov file" *after* a full-length simulation has been paid for. The run and the conversion now
  happen with the current directory set to the model directory and a plain base name; only the
  converter's `-output_file_path` takes a real path, and a UNC path into the share works there.
  Each seed deletes its own container, log and tables afterwards, because the model directory is
  the only directory the simulator looks in and a seed list would fill it.
* a series export must narrow its selection: the converter aborts when asked for every vector, so
  `fetch_reference.sh` refuses an empty pattern list and any pattern that selects everything.
* `-probe` is a result-set **name** resolved against the model directory, exactly like `-ov_file`.
  Given a path the run reports a recoverable error, completes and records nothing (measured
  2026-12-10, correcting the 2026-12-09 entry that said the run aborts), so `fetch_reference.sh`
  refuses a path shape up front and passes a bare name.
* `-record_gstats TRUE` records **global** statistics only: 37 rows, all `<group>.<statistic>`. The
  probe route is the one that reaches a statistic a model registers locally - 315 rows on the same
  scenario, local ones named `<network>.<node>.<group>.<statistic>`. (That is the composition of a
  probe file that names no module, which is what the shipped ones do. Our own probe list names a
  module, and then the name has five parts - section 13.)

The text layouts the parsers were written for were wrong in both modes; section 12 has the measured
ones and the parsers now check their own column labels against the declared format.

## 6. What is validated so far

| case | what it checks | reference | verdict today |
|---|---|---|---|
| `ptp-link-throughput-delay` | one periodic source over a 1 Mbit/s point-to-point link with 2 ms delay: the link's bit rate, packet rate and utilization, the mean and worst end-to-end delay, and the offered and delivered packet rates as controls. Also covers the `.nlm` path (the model is written, read back and instantiated). | **the reference simulator, 10 seeds** (`opnet.ref`), and analytic underneath - everything is exact (100000 bits/s, 100 packets/s, 10 % utilization; 1 ms transmission + 2 ms propagation) | **pass** - see section 18 |
| `mm1-queue` | source → autonomous-service FIFO → sink built from the standard process models on the FSM/KP engine: the mean interarrival time and the mean packet size where they are drawn, the sojourn time, the carried bit and packet rates, and the mean number in the system. The cleanest three-way check in the catalogue - every one of the six numbers has an exact closed form - and the one case whose closed form had to be corrected to match the model: both source models round the drawn packet size UP to a whole number of bits, so the service time is a scaled geometric and the queue is M/G/1, whose Pollaczek-Khinchine mean is 0.159 % above the M/M/1 idealisation. Runs on 2 partitions / 2 threads, so the gate exercises the parallel engine; `chains > 1` builds several independent queues and spreads them over the partitions (used by the determinism test) | **the reference simulator, 60 seeds** (`opnet.ref`, scenario `NLMM1-queue`), and the M/G/1 closed form underneath for all six | **pass** - see section 20 and `sim/validation/cases/mm1-queue.md` |
| `aloha-bus-collisions` | 120 transmit-only stations and one receive-only monitor on a shared bus, all taps at the same position and the medium's per-metre delay zero, at THREE offered loads on three independent buses in one network: `G` = 0.25 (below the throughput peak), 0.5 (at it) and 1 (past it, where 86 % of receptions are destroyed). The stations have no receiver and no MAC, so carrier sense is not disabled but physically impossible and the medium is unslotted ALOHA - which is established from the node models' behaviour rather than from any name (`sim/validation/cases/aloha-bus-collisions.md` section 1). Four numbers per load: the offered packet count as the CONTROL, the loss ratio, and the accepted packets and bits. It is the second independent reading on collision behaviour after `eth-coax-collisions`, and the first with no deference machinery in the picture at all | **the reference simulator, 24 sampled seeds** (`opnet.ref`, scenario `NLAL-aloha3`), and analytic underneath for all twelve - the finite-`N` closed form `1 - exp(-2G(N-1)/N)` and `G exp(-2G(N-1)/N)` | **pass** - 12 of 12, the two simulators within 0.31 % on every number and both within 0.72 % of the closed form. It does NOT reproduce E-V6 (destroyed receptions per offered packet, ours/reference = 0.99986, 0.99955, 0.99936, against 0.149 and 0.155 in `eth-coax-collisions`), which confines that defect to the deference machinery; section 19 |
| `eth-coax-bus-csmacd` | four stations on one 10Base2 coaxial segment, built from the ethernet module's own process models through `EthBuilder` (bus MAC, deference process, bus transceivers, bus medium). Collision-free by construction - the periodic streams are staggered by interval/stations and the runner refuses the case if that stops holding - so the frame delay, the offered and carried load and the attempts per frame are all exact. Checks the frame geometry (payload + 208 bits, preamble included), the tap-to-tap propagation, the span of the delay statistic, that nothing is lost or duplicated, and that an idle medium costs one attempt per frame | **the reference simulator, 10 seeds** (`opnet.ref`), and analytic underneath | **pass** - see below |
| `eth-coax-collisions` | the LOADED coaxial segment, and the first case that exercises contention: two independent 10Base2 segments in one model, six stations each, Poisson traffic at about 30 % and 69 % of the channel, so deference, collisions, the truncated binary exponential backoff, the jam and the 16-attempt retransmission limit all fire. Nothing in it is exact: the backoff draws random numbers, so only the aggregate over the seed list is comparable. Compares the collision count, the attempts per frame, the mean frame delay, the carried load and - as the control - the offered load, at both operating points | **the reference simulator, 20 seeds** (`opnet.ref`); analytic only for the two offered loads | **4 pass, 0 fail, 6 inconclusive** since the seven-state deference model of 2026-12-17 (case notes section 13); **6 pass, 0 fail, 4 inconclusive** from the E-V6 fix of 2026-12-11 until then (section 11), and 4 pass, 1 inconclusive, 5 fail before that - the traffic agreed and the contention did not - with the audit of 2026-12-10 (section 10) locating the cause well enough to fix it. One residual, and it is the same one: the loaded-point frame delay is about a tenth low (-10.33 % on two states, -12.13 % on seven, a move the 20-seed noise cannot distinguish from zero). The two lines that slipped from pass to inconclusive in 2026-12-17 stay inside their bands and moved because a new statistic wire shifted same-time event ordering, not because anything about deference changed; section 13 measures that. Still not in the suite gate, because an inconclusive verdict is not an agreement |
| `eth-switched-lan` | four stations on four full-duplex 10 Mbit/s links into the four ports of one learning bridge, built through `EthBuilder` (station MAC in full duplex, point-to-point transceivers, bridge dispatch + MAC relay entity + spanning-tree entity). The stations talk in pairs, so every frame crosses the switch between two different ports; the streams are staggered and the runner refuses the case if the switch could ever be busy when a frame arrives, so all six numbers are exact. Checks the store-and-forward delay (two transmissions, two propagations, one relay service time - 244.6 us), that the delay statistic is NOT restarted at the bridge port, what `Load` counts on each side of the bridge (payload at the station, whole frame at the switch port) and that one forwarded copy per frame means nothing was flooded and nothing was lost | **the reference simulator, 10 seeds** (`opnet.ref`), and analytic underneath | **pass** - see below |
| `ip-forward-chain` | one CBR flow over four point-to-point hops and three statically routed `ip_dispatch` routers, built from the `ip` module's own process models with a raw IP traffic generator above `ip_encap`. Below congestion by construction (21.1 % of a link, 0.05 % of a forwarding CPU, and the runner refuses the case if that stops holding), so the end-to-end delay, the per-hop forwarding delay, the hop count and the four packet/bit rates are all exact. Checks the forwarding path itself: the static-route lookup, the TTL decrement (as `IP.Number of Hops` = 33 - TTL), the per-hop forwarding-CPU service, per-hop losslessness and that the end-to-end delay accumulates exactly four hops and three services. It does NOT check our own PPP framing or per-hop serialisation: with no transmitter module the per-hop delay is a constant the case computes, so 99.86 % of the compared delay is that constant (section 14; `sim/modules/ip/tests/test_ppp_framing.cpp` guards the framing instead). The seven statistics carry four quantities. Runs on 4 partitions / 4 threads, so it is the first *protocol* model the gate cuts four ways | **the reference simulator, 10 seeds** (`opnet.ref`), and analytic underneath | **pass** - 7 of 7, 5 of them bit-identical; see below |
| `tcp-transfer` | one 584008-byte TCP transfer over a 1 Mbit/s serial link with a 25 ms one-way propagation delay, lossless by construction: the delivered and offered byte counts, the window throughput, the number of segments the server sent, the highest sequence number it sent, the peak congestion window, the TCP-level duration of the transfer and the application-level response time. Exercises the handshake, segmentation, the delayed-ACK clock, slow start to `ssthresh` = 65535 and congestion avoidance beyond it, the receive-window limit and the graceful close. Exercises nothing a loss triggers | **the reference simulator, 10 seeds** (`opnet.ref`), and analytic underneath for four of the seven | **pass** - see below |
| `udp-app-throughput` | one application's traffic carried end to end by UDP over IP across a router: a video-conferencing source with a CONSTANT 1000-byte frame every 100 ms, through `gna_clsvr_mgr`/`gna_video_*`, `tpal_v3`, `rip_udp_v3`, `ip_encap_v4` and `ip_dispatch` on three nodes, the router with the Central Processing CPU at its measured 50000 packets/s. The first case with the whole stack above the link in the path. Nine numbers in three layers (application bytes and packets, UDP bytes, TPAL session bytes and session delay) plus the end-to-end delay at the receiving application; the layering is what pins the UDP and IP header sizes the delay arithmetic depends on. Runs on 2 partitions / 2 threads. One declared non-correspondence: our link is a pure-delay stream and theirs an Ethernet MAC (see `sim/validation/cases/udp-app-throughput.md`) | **the reference simulator, 10 seeds** (`opnet.ref`, scenario `NLUDP-vconf`), and analytic underneath | **pass** - 9 of 9, sd = 0 on every statistic on both sides; see below |
| `rip-convergence` | the project's first routing-protocol comparison. Five pure serial routers in a line, RIP on every connected interface with the reference model's own defaults, link 2 broken at 60 s. Compares the forwarding table of every router at **three** instants - converged, mid-break with the poisoned routes still held, and final (60 metrics, each of which must agree exactly) - the update traffic the network generates and the part of it that is delivered, the message counts of three senders and two receivers, and - as a distribution - when each router's table reached the converged state | **the reference simulator, 60 seeds** (`opnet.ref`, two channels: probes and the OT routing-table report), and analytic underneath - including a closed form for `r2`'s convergence time | **pass**, 72 of 72 - see sections 12.1, 12.2 and 16 and `sim/validation/cases/rip-convergence.md`. Of its two open disagreements R-V1 is now closed as not reproducible (it was measured against a seed lattice) and R-V2 stands: `sim/docs/rip.md` |
| `ospf-convergence` | four routers in one OSPF area 0 over five point-to-point links whose rates make every auto cost an exact integer and leave no equal-cost tie; each router starts at a `uniform (5, 10)` s draw, forms an adjacency on every interface, exchanges databases and runs SPF, and at 120 s the r2-r3 link fails and the network re-converges. Compares the OSPF control traffic r1 sends (as bits AND as sample writes, so a wrong packet size and a wrong packet count are different failures) and receives, and the re-convergence duration the reference's own routing-convergence package measures, at an endpoint of the failed link and two hops away. Runs on 2 partitions / 2 threads; the determinism gate reports 7 effective configurations. Built on the real `ip` module, so the OSPF packets travel through IP | **the reference simulator, 10 seeds** (`opnet.ref`), plus a closed form for the five timing and structural numbers, plus the reference's own exported routing tables for the per-prefix costs (eighteen of them, over the converged and the intact network) | **pass** - 8 pass, 0 fail, but those eight comparisons carry two independent random quantities and one constant, and the reference's seeds sweep its first random draw rather than sampling it, so the traffic p-values are nominal; §14 |

**Which names were actually checked.** `Traffic Sink.Traffic Received (bits)`, `(bits/sec)`,
`(packets)`, `(packets/sec)` and `Traffic Sink.End-to-End Delay (seconds)` are registered exactly
like that by the standard traffic sink, local and global; the standard source registers
`Generator.Traffic Sent (bits/sec)` and `(packets/sec)` and reads the attributes `Packet
Interarrival Time`, `Packet Size`, `Start Time`, `Stop Time` and `Packet Format`. Those are exact,
and `tests/test_cases.cpp` now pins every `Traffic Sink.*` and `Generator.*` name and pattern of
the catalogue to that list, so a new case cannot reintroduce a near miss. (There was one: the
netmodel sink behaviour spelled the delay statistic `(sec)`, so our simulator published one
statistic of theirs under two names and the point-to-point case's pattern would have matched
nothing in a real export. It is now `(seconds)` everywhere.)

`Generator.Packet Size (bits)` and `Generator.Packet Interarrival Time (secs)` join that list as of
the `mm1-queue` capture (section 18), and with them the two attribute facts the case rests on, both
read from the generated EMA code of an installed node model rather than from documentation: the
source's `Packet Size` is declared in **bits** (default `constant (1024)`), where the bursty
source's attribute of the same name is a size in bytes, and `Start Time` is a double while the three
distribution attributes are strings - in a varargs attribute list that difference is not an error,
it is a garbage value.

**Which names are still guesswork.** Three of the compared names are *not* attested as composed:

* the link throughput's direction suffix. Everywhere a link statistic is registered in the install
  the suffix is `->` appended with no space; the ` --> ` form appears only in the human-readable
  annotation beside it. The pattern uses `->`; the first real export settles it.
* the two bus-receiver names. The owner `channel [0]` and the statistics `throughput
  (packets/sec)` and `packet loss ratio` are real, but a promoted channel statistic is named
  `<module>.channel [0].<statistic>` there with the model group (`bus receiver`,
  `point-to-point receiver`) kept as a *separate field*, so the pattern keeps the group out of the
  name and the alternative composition is recorded in each `StatTarget::comment`.

Each of those three patterns is marked UNVERIFIED in the case definition. Re-parsing a staged file
after a pattern fix is cheap (`netlab-validate parse-export`), and `build_reference` refuses an
export in which a mapping matches nothing, so a wrong guess is a named error rather than silent
data loss.

The coax case's four patterns are no longer among the guesses: they are the ones a real capture
matched. Note what the capture cost: the three local patterns as first written
(`...s1.Ethcoax.<statistic>`) would have matched **nothing**, because a probe that names a module
puts the module in the hierarchical name. That is exactly the failure the paragraph above says is
"a named error rather than silent data loss", and it was - the conversion came back empty and said
which pattern produced it.

**Nine of the eleven cases are now compared against the real reference simulator** (all
2026-12-10): `eth-coax-bus-csmacd`, the first in the project, `eth-switched-lan`,
`eth-coax-collisions`, `ip-forward-chain` (section 14), `udp-app-throughput` (section 15),
`tcp-transfer`, `rip-convergence` (section 16), `ospf-convergence` (section 17),
`ptp-link-throughput-delay` (section 18), `aloha-bus-collisions` (section 19) and `mm1-queue`
(section 20) - which is to say ALL ELEVEN of them. Each one's
reference numbers come from runs of a scenario that exists on the reference side, built by an EMA
program rather than by hand (section 13) - ten runs each, twenty for the loaded coax case,
twenty-four for the ALOHA bus and sixty for the RIP and M/G/1 cases (section 12.2 measures why
twenty was not enough for its five distributional comparisons). Ten of the eleven agree on every
compared statistic; the loaded coax case does not, and that disagreement (E-V6) is the most
valuable thing these captures have produced - the more so since it was FIXED the next day against
IEEE 802.3 clause 4.2.3.2.1, which is what a disagreement is for. The case now reads 6 pass,
0 fail, 4 inconclusive: the collision count moved from 85 % low to about 2 % low, and what is left
is the loaded-point frame delay. `aloha-bus-collisions` (section 19) is the case that bounded it
first: the same medium with the deference machinery taken out of the picture agrees on all twelve,
which is what confined E-V6 to deference and told the fix where to go.

`rip-convergence` is the first comparison in the project that is about a *protocol's decisions*
rather than a link's arithmetic: 60 of its 72 compared numbers are metrics in a forwarding table,
read at three instants - converged, mid-break while the poisoned routes are still held, and
final - and they have to agree exactly or not at all (section 16). `ospf-convergence` (section 17)
is the first *stochastic* comparison at a protocol layer: its control traffic is a count of
jittered Hellos, and its seeds are real replications on our side only - the reference's are a
lattice sweep of its first random draw, measured in section 12.1 and flagged by the harness since.
The remaining ready cases are still checked against closed-form theory only, which is a
strong check of our arithmetic and of the mechanisms (transmission and propagation delay, queueing,
collision detection, the random streams) but says nothing about *fidelity to OPNET's choices* where
OPNET had a choice. The reports say which of the two each line rests on.

### Nine modules with no case at all: the specifications (2026-12-17)

Eleven cases cover `netmodel`, `process`, `ethernet`, `ip`, `tcp`, `udp`, `apps`, `rip` and `ospf`.
**Nine modules have no comparison case of any kind**, and coverage is not fidelity: `bgp`, `eigrp`,
`isis`, `mpls`, `multicast`, `arp`, `atm`, `framerelay`, `wireless` are pure coverage today.

One **specification** per module is now written, in `sim/validation/cases/`, each labelled as a
specification in its own first line. A specification is not case notes: it is written *before* any
reference data exists and says what topology and configuration is to be run on both sides, which
statistics are compared by their exact registered names and at what dimension, what the acceptance
band is and where that number comes from, what would make the case inconclusive rather than failing,
and what the case does **not** test. The reason to write one is the rule of section 8 step 5 - a
seed list and a band must be declared before the capture, so the history shows the order - extended
from the band to the whole case definition.

| case id | module | status | the comparison |
|---|---|---|---|
| `eigrp-line-convergence` | `eigrp` | **specified, not yet measured** | five routers in a line, one AS, link 2 broken at 60 s. Traffic rates, `EIGRP AS.Routing Table Size` and the forwarding table at three instants through the OT channel. Nearly deterministic on both sides: the protocol draws exactly one jitter, of at most 1e-5 s, on each side |
| `isis-l1-l2-convergence` | `isis` | **specified, not yet measured** | four routers, one level-1 area, five point-to-point links, one failure at 120 s - `ospf-convergence`'s graph with a different protocol on it. The forwarding tables at two instants and nothing else; it would be the first case whose entire evidence comes through the OT routing-table channel |
| `bgp-two-as-prefix-exchange` | `bgp` | **specified, blocked** | four routers, two ASes, one eBGP and two iBGP sessions, ten prefixes per AS. Message counts per type index plus the Loc-RIB through the OT channel |
| `mpls-rsvp-te-signalling` | `mpls` | **specified, blocked** | four label-switching routers in a line, one RSVP-TE LSP. The control plane only: Path and Resv rates, and the path, reservation and blockade state counts |
| `igmp-pim-sparse-join` | `multicast` | **specified, not yet measured** | a source, an RP, two routers, two receivers on two segments. The IGMP exchange, the PIM-SM control and register traffic, and the replication ratio at the IP layer |
| `arp-resolution-and-ageing` | `arp` | **specified, blocked** | `eth-switched-lan`'s four stations and bridge with a real IP stack, the cache timing out repeatedly. Built entirely out of Ethernet and IP statistics |
| `atm-aal5-pvc-switching` | `atm` | **specified, not yet measured** | two hosts, one switch, one CBR PVC, AAL5, lossless and uncongested. Cell and AAL5 delays, the per-class delays, the cell-loss ratio and the switch's per-port rates |
| `framerelay-pvc-cir-policing` | `framerelay` | **specified, not yet measured** | two FRADs and one switch, offered at 1.675x CIR so the policer tags and discards nothing. Seventeen per-PVC numbers |
| `wlan-dcf-two-station` | `wireless` | **specified, not yet measured** | two stations ten metres apart, no access point, clean channel. Load and throughput, one transmission attempt per frame, and the backoff distribution against the standard's 15.5 slots |

**Five of the nine are blocked only by mechanical work** - `eigrp`, `isis`, `atm`, `framerelay`,
`wireless` - which is the same list in each file: the module's library on `netlab_validate`'s link
line, a `case_*.cpp` with a runner in `builtin_runners()`, an entry in `cases.cpp`, `--require-pass`
raised, and an EMA generator beside `nlrip.em.c` outside this repository.

**Four are blocked structurally**, and each file names the blocker in its second section:

* **`bgp`** - the `tcp` module hands a datagram down with an ICI whose destination address is a
  *string* and `ip_encap` reads it as an integer, so BGP has no forwarding path and every network
  test runs against a relay stub. A case on that stub would be comparing our stub against their
  stack.
* **`mpls`** - our `ip` never fills the FEC name and never invokes the MPLS manager, so no FTN entry
  can match on a real IP path. The data plane is unreachable; the specification is for the
  signalling plane, which is, and it asks for three repairs first.
* **`arp`** - ARP cannot run next to the real `ip` module (it requires a module-data type tag `ip`
  does not publish, and reaches its own fatal path) and has never been wired to the real `ethernet`
  MAC.
* **`multicast`** - only for part of its set: the four `IP Interface.*` names need a statistic rename
  here and carry background traffic there.

**What the specifications established about the two sides' statistic vocabularies**, which is the
part worth keeping whatever happens to the cases:

* **`framerelay` is 35 of 35 attested verbatim, in both directions**: every name our module
  registers is in the installation, and every `Frame Relay*` name in the installation is one we
  register. No other module in the set is exact in both directions.
* **`atm` is 39 of 39 reference names** - 25 as joined `Group.Name` literals and 14 as (group, name)
  pairs, which is what a dimensioned registration produces, because it passes the two as separate
  arguments and the joined string never exists in the file. `sim/docs/atm.md`'s count of 25 is right
  and its withdrawal of open item 35 is right; the method lesson - **check both forms** - now has a
  second worked example.
* **`bgp` (9 names, 13 registrations), `eigrp` (13) and `wireless` (32 WLAN names)** are each
  attested verbatim and name-for-name complete against the install's own statistic groups, with two
  exceptions: the reference's base WLAN MAC also registers a global
  `Wireless LAN.Network Load (bits/sec)` which we do not, and `radio receiver.signal/noise ratio
  (dB)` is **attested nowhere in the installation** - it is a house name, and since the harness
  compares by name a target carrying it could never match.
* **`multicast`** is 20 of 24 verbatim; the four `IP Interface.*` names are the composition mismatch
  above, and `sim/docs/spec-ip-multicast.md` 23.3 states the base names with a prefix the reference
  does not use.
* **`isis`** is the opposite case and corrects this project's own record. `sim/docs/spec-isis.md`
  18.1 states that the reference's `isis` process model declares **no** statistics and that there is
  no global `ISIS.Traffic Sent (bits/sec)`. Both are wrong: a plain string scan prints nine names
  outside the model's C block, and its declaration table - decoded, and cross-validated against the
  `rsvp` model whose 13-local/2-global split is independently countable from its registration calls
  - reads **6 local and 3 global**, the third global being exactly the traffic name said not to
  exist. What survives, and is the important half, is that **nothing under the install's `isis/`
  tree ever registers any of them**: there is no registration, write or handle declaration in any of
  its twenty-two files, so the five traffic declarations produce zero samples in any reference run
  and only the four convergence names get handles, through the shared package.
* **`arp` registers nothing on either side**, and that is measured rather than assumed: the
  installation's ARP process model's C body has zero registration calls and no `ARP`-prefixed
  statistic-group literal exists anywhere in the install.

**What four of the nine agree about and cannot compare: the convergence statistics.** `bgp`,
`eigrp`, `isis` and `multicast` all declare the reference's `Router`/`Network Convergence Duration`
and `Activity` names, all four are attested in the install, and in every case the series come from
the reference's shared routing-convergence package, which has no equivalent here. BGP registers none
of its four at all; EIGRP registers all four and never writes the two Durations; IS-IS writes all
four under **our own** quiet-period rule, exposed as a simulation attribute, which was chosen here
and not measured there; multicast never registers the two network-wide ones. `rip-convergence`
refused its two convergence statistics on the same grounds in 2026-12-10 and the refusal has held
up. **A convergence-duration comparison is impossible for every routing protocol in this project
until that package's rule is measured**, and that measurement - not any individual case - is the
single highest-value piece of reference-side work outstanding.

### The simulator-vs-simulator comparisons

Four of the eight are written up here, in the order they were made; the other four have sections of
their own, because each one also established something about the capture route:
`ip-forward-chain` section 14, `udp-app-throughput` section 15, `rip-convergence` section 16 (the
OT routing-table channel) and `ospf-convergence` section 17. Every branch that added one of them
called itself "the second comparison" while it stood alone; the numbering here is the integration
order and nothing else.

### Simulator-vs-simulator, 1: `eth-coax-bus-csmacd`, the first comparison in the project

Ten seeds on each side (1, 9001, 17001, ..., 73001 - the same list, so the samples are paired),
window [10, 100) s, our side through `EthBuilder`, the reference side through
`-probe NETLAB-ethcoax4`:

| statistic | reduction | reference | ours | difference | band | verdict |
|---|---|---|---|---|---|---|
| `(global)` `Ethcoax.Delay (sec)` | mean | 0.00012105000000066155 s | 0.00012104999999996998 s | 6.92e-16 s, -5.7e-12 relative | 3e-14 s | pass |
| `s0.mac` `Ethcoax.Load (bits/sec)` | sum/time | 100000 | 100000 | 0, bit-identical | 1e-7 | pass |
| `s1.mac` `Ethcoax.Traffic Received (bits/sec)` | sum/time | 100000 | 100000 | 0, bit-identical | 1e-7 | pass |
| `s0.mac` `Ethcoax.Transmission Attempts` | mean | 1 | 1 | 0, bit-identical | 1e-12 | pass |

Both sides are deterministic here - all ten runs of each give the same number to the last bit - so
the verdict takes the exact branch of section 2's rule (`|d| <= Delta`) and no t-test is involved.
That is the strongest statement this harness can make, and it is available only because the
operating point was chosen to be collision-free.

**No compared number disagrees.** The one non-zero difference among them is the frame delay,
6.9e-16 s on 1.2105e-4 s: the reference's mean sits 6.6e-16 s above the exact
`(1000 + 208)/1e7 + 2.5e-7` and ours 3e-17 s below it. What that difference *is* - re-derived from
the staged series on 2026-12-10, after a first write-up got it wrong - is the next subsection.
Three of the four statistics are bit-identical across the two simulators.

### Where the 6.9e-16 s comes from: both sides difference two absolute times

The first write-up of this called it "the floating-point accumulation of ~36000 additions of the
same value". That was wrong, and it is wrong in a way worth recording: a naive sum of 36000
*identical* doubles of value 1.2105e-4, divided by 36000, comes out at 1.2105000000004559e-4, i.e.
+4.6e-17 - fourteen times too small for the measured +6.6e-16, and the wrong sign for our own
-3.0e-17. The mean is not where the difference is made. **Each individual sample is.**

Reducing the staged series of seed 1 by hand
(`~/netlab-oracles/opnet/ema/refroot/eth-coax-bus-csmacd/staging/seed-1.txt`, 39961 delay rows,
printed to 17 decimals) shows that the reference's delay samples take only a handful of distinct
values, and which value a sample has depends on **when** it was taken:

| submit instant | printed delay | samples in [10, 100) | offset from 1.2105e-4 |
|---|---|---|---|
| t in [10, 16) | 0.00012104999999885 | 2401 | -1.15e-15 |
| t in [16, 32) | 0.00012105000000062 | 6399 | +6.20e-16 |
| t in [32, 64) | 0.00012104999999707 | 12800 | -2.93e-15 |
| t in [64, 100) | 0.00012105000000417 | 14400 | +4.17e-15 |

Those are the binades of a double, and the value is **constant through each binade**: the eleven
binades the full series spans, [0.0625, 0.125) s to [64, 128) s, carry ten distinct values in all
(two pairs of binades happen to share one), and the only departures from one value per binade are
two single samples sitting on a binade boundary, where a frame's submit instant and its reception
instant fall on opposite sides of it. So the reference's delay sample is the difference of two absolute
simulation times held as doubles: the subtraction of two times within a factor of two of each
other is itself exact, and what the sample carries is the rounding of those two times onto the
double grid at that instant - spacing `ulp(t) = 2^-52 * 2^floor(log2 t)`, hence up to `ulp(t)` for
their difference. Measured over all 39960 samples of the series, no sample deviates from the exact
1.2105e-4 by more than `ulp(t)` and the largest deviation is **0.72 ulp(t)** (in [0.25, 0.5) s);
`ulp(t)` is 7.1e-15 s just below t = 64 s and 1.42e-14 s from there to t = 128 s. What a sample is
*not* is a function of `t` alone: reproducing the exact value needs the order in which their
pipeline adds the transmission and the propagation terms, which we do not model. The bound does not
need it.

Our side does the same thing: `EthernetMac` stores the submit instant as a double in seconds in
the frame (`sim/modules/ethernet/src/mac.cpp`, `kSubmitTime`) and subtracts it from
`op_sim_time_sec()` at reception. Our absolute times are exact picosecond counts, but converting
two of them to double and subtracting carries the same `ulp(t)`-scale error - recomputed over this
case's own write schedule, our samples land on the same grid and reach 1.0e-14 s of offset near
t = 100 s.

A window mean is therefore the sample-count-weighted average of those grid values, and it depends
on which binades the window covers. Re-reducing the **same** staged file over other windows:

| window | reference mean - 1.2105e-4 |
|---|---|
| [10, 100) s (this case) | +6.60e-16 |
| [20, 100) s | +7.98e-16 |
| [30, 70) s | **-1.69e-15** |
| [40, 90) s | +7.62e-16 |
| [50, 100) s | **+2.18e-15** |

Two of those are outside the 1e-15 s band this case declared until now, so the 1.44x margin at
[10, 100) was a property of which quantisation values this window happens to cover and not of the
two models. The band was sized from our side alone ("averaging 36000 picosecond-derived values
drifts by about 3e-17 s") and never accounted for the reference side's 20x larger per-sample
noise.

**The band is therefore re-sized from the noise, to 3e-14 s absolute**, and the argument is a
bound rather than a measurement: each side's sample is the difference of two absolute times no
larger than the run duration `T`, each of them rounded onto a grid of `ulp(T)` or finer, so a
sample carries at most `ulp(T)`, a window mean - an average of such samples - carries at most
`ulp(T)` as well, and the difference of the two sides' means at most `2 * ulp(T)`. For `T` = 100 s,
`ulp(T)` is 2^-46 = 1.4211e-14 s, so the bound is 2.84e-14 s, rounded up to 3e-14. The measured
worst case above, 0.72 ulp(t) per sample, sits inside it with room to spare. That number is a property
of `duration_s`, not of this scenario: a longer run needs a wider band, and
`tests/test_cases.cpp` checks the declared band against `2 * ulp(duration_s)` so it cannot be
left behind.

**The verdict does not turn on this change.** The measured difference, 6.92e-16 s, is inside the
old 1e-15 s band too (by 1.44x) and inside the new one by 43x, so nothing here is a band widened to
keep a pass: it is a band that was too tight to be *true* - of the five windows above, two would
have failed it on reference data that agrees with ours to the last bit the arithmetic allows. A
band is a claim about what the two models may differ by and not a claim about this window.

It still discriminates by a wide margin. Our own time grid is 1 ps, so the smallest difference
that could be a *modelling* difference at all is 1e-12 s - 33 times the band - and the frame
geometry errors this case exists to catch are 1e-7 s per bit of frame size and 6.4e-6 s for the
64-bit preamble: seven and eight orders of magnitude above it. A band of 3e-14 s accepts the
arithmetic and refuses everything else.

**One real modelling difference did come out of it**, in a property of a statistic that none of
this case's reductions looks at, and it is a defect of ours. The raw series - which the probe route
gives us for the first time - shows that the reference writes the falling edge of
`Ethcoax.Load (bits/sec)` at the *end of the frame's transmission*, 120.8 us after the rising edge,
while we write both at the same instant. Their `Load` is a held level, ours an impulse. `sum`,
`count`, `mean` and `sum-per-time` are all identical either way, which is why the case passes and
why its pass is not hiding anything; a `time-average` of the same statistic is 12.08 bits/s on
their side and 0 on ours. It is quantified and written up as issue **E-V5** in
`sim/docs/ethernet.md` - with the note that a statistic's *shape* has to be compared on the series,
not on a reduction, which is a lesson for every case after this one. **Fixed 2026-12-10**, in the
coax MAC only and on six statistics rather than two: no reduction any case uses moved, because they
are all `sum` or `sum-per-time` and both are invariant under where in the frame the falling edge is
written.

### Simulator-vs-simulator, 2: the loaded coax, and the first real disagreement

`eth-coax-collisions`, 2026-12-10. Twenty paired seeds on each side (1, 4001, ..., 76001), window
[5, 30) s, our side through `EthBuilder`, the reference side through `-probe NLCOL-load2`. Two
independent segments in one model, so each seed measures both operating points at once; the probed
station of each segment is its station 2.

**Independently audited on 2026-12-10** - it was the last shipped case that had not been - and the
verdict below stands. The audit is section 10 of `sim/validation/cases/eth-coax-collisions.md`: it
re-ran seed 1 on the reference simulator and reproduced all ten of its numbers bit for bit, checked
every parameter of our model against the generator that built the reference scenario, re-derived
two of the reference numbers by hand from raw series, and bounded the seed lattice at 0.07 % of the
aggregates against disagreements of 85 %. It changed two things, neither a verdict: the *stated
cause* of E-V6 (the medium does carry the per-tap propagation delay; the defect was the
same-timestamp tie alone) and the element-count bias below. It also found that the collision count
and the attempts per frame are two readings of one quantity on both sides, so "5 fail" is four
independent failures and one corroboration.

| statistic | offered load | reference | ours | difference | band | verdict |
|---|---|---|---|---|---|---|
| `Ethcoax.Load (bits/sec)` sum | 29.7 % | 11 964 000 | 11 933 200 | -0.26 % | 2.696 % | pass |
| `Ethcoax.Traffic Received (bits/sec)` sum | 29.7 % | 11 971 200 | 12 004 800 | +0.28 % | 2.981 % | pass |
| `Ethcoax.Collision Count` sum | 29.7 % | 221.75 | 33.15 | **-85.1 %** | 7.631 % | **fail** |
| `Ethcoax.Transmission Attempts` mean | 29.7 % | 1.14691 | 1.02221 | **-10.9 %** | 0.945 % | **fail** |
| `Ethcoax.Delay (sec)` mean | 29.7 % | 1.00551 ms | 0.99360 ms | -1.19 % | 1.278 % | inconclusive |
| `Ethcoax.Load (bits/sec)` sum | 69.2 % | 27 731 200 | 27 759 200 | +0.10 % | 1.717 % | pass |
| `Ethcoax.Traffic Received (bits/sec)` sum | 69.2 % | 27 887 600 | 27 943 600 | +0.20 % | 1.855 % | pass |
| `Ethcoax.Collision Count` sum | 69.2 % | 3753.75 | 582.1 | **-84.5 %** | 3.249 % | **fail** |
| `Ethcoax.Transmission Attempts` mean | 69.2 % | 2.08218 | 1.16784 | **-43.9 %** | 1.299 % | **fail** |
| `Ethcoax.Delay (sec)` mean | 69.2 % | 4.5054 ms | 1.7000 ms | **-62.3 %** | 10.69 % | **fail** |

**What agrees is the control, and that is what makes the rest a finding.** The traffic each MAC is
handed and the traffic each MAC decapsulates agree to within 0.3 % at both operating points, so
the two simulators are offered the same Poisson traffic, build the same frames and carry the same
load over the same medium. The disagreement is in the contention machinery alone: ours collides
**6.5 times less often** than the reference's at both loads, and at the loaded point our mean frame
delay is 2.6 times smaller. It is written up as issue **E-V6** in `sim/docs/ethernet.md`, with the
three-station isolation that says exactly which tie our event order resolved the wrong way.

**Fixed 2026-12-11**, in the ethernet module and against IEEE 802.3 clause 4.2.3.2.1 rather than
against the numbers below: a station whose interframe gap expires at the instant a carrier reaches
its tap must transmit, because that instant is the end of the gap's Part 2. The collision counts
went from -85 % to -2 %, the attempts per frame from -11 % and -44 % to -0.1 % and -1.0 %, the
light-load frame delay from the case's one `inconclusive` to a pass, and the four traffic controls
did not move - so `4 pass, 5 fail, 1 inconclusive` became `6 pass, 0 fail, 4 inconclusive` with
every band, seed and reduction untouched. One residual is open: the loaded-point frame delay, now
10.3 % low instead of 2.6x, which is about how long a frame WAITS rather than how often it
collides. Case notes section 11.

Two details of the verdict are worth naming rather than glossing:

* the 29.7 % **frame delay** reads `inconclusive`, not `pass`. Its difference (-1.19 %) is inside
  the band (1.278 %) so the comparison cannot call it a failure, but the difference test does
  reject at n = 20 - the two means are distinguishable and the band is not quite tight enough to
  establish equivalence. That is the honest answer for a quantity whose difference is 93 % of its
  band, and it is the rule of section 2 working as intended rather than a result to round off.
* the **bands are all different**, from 0.945 % to 10.69 %, because each is `3 * se(difference) /
  |reference mean|` computed from the two measured 20-seed spreads and nothing else. They were
  fixed before the difference of the means was looked at, and no choice of band could have changed
  the five failures: the smallest of them is 10.9 % against a 0.945 % band, the largest 85 %
  against 7.6 %.

#### What this capture cost, and the two measured facts it produced

The reference side is captured from the **summary** export (`-vector_header`), clipped to the
measurement window, not from the sample series: at this operating point every statistic has tens of
thousands of samples per seed, so the series route would be ten conversions and tens of megabytes
of text per seed for numbers the summary gives as one row each. Two consequences, both measured:

* **every reduction in the case is `sum` or `mean`**, because `header_value()` refuses
  `sum-per-time`, `count-per-time` and `time-average` from a summary export. A rate is therefore
  compared as the window's `sum`, which is the same claim divided by a window length both sides
  share. That restriction is right for an *unclipped* summary and arguably too strong for a clipped
  one, where the harness already checks `#@window` against the case's window; relaxing it would be
  a change to the parser and is deliberately not made here.
* **the clip is not exact at its edges.** MEASURED on a 60 s run clipped to [10, 20] s: the
  summary's own Min Time came back as 9.9977 s and its Max Time as 20.0085 s. The converter keeps
  the one sample immediately before the lower bound and the one immediately after the upper bound,
  so a clipped summary covers a window wider by at most one sample at each end - 2 samples in about
  5 000 here, one to two orders of magnitude below the spread the bands are sized from.
* **and `# elements` counts the converter's own end-of-vector row, so a `sum` taken as
  `mean x count` is high by one mean sample.** MEASURED 2026-12-10 by the independent audit of this
  case (`sim/validation/cases/eth-coax-collisions.md` section 10), by re-running seed 1 and
  exporting the same statistics as a raw series beside the summary: the summary's count for the
  probed station's `Load (bits/sec)` is 2958 and the series holds 2957 values plus one trailing row
  whose "value" is the marker `Vector end`; the Sample Mean is the mean of the 2957, so the exact
  window sum is 11 824 000 bits where `mean x count` gives 11 827 998.65. Together with the
  pre-window sample of the bullet above, the bias on a `sum` from a clipped summary is
  `+1/(count-1)` plus the value of one sample: measured at +0.034 % on that load sum and +1.03 %
  on the collision count, both far inside the bands, so no verdict of this case moves. It is not
  patched in `header_value()`, because a summary row cannot say whether its count includes the
  marker - the [10, 20] s export above does **not** have one, its count matching its series
  exactly, because its window ends before the vector does. **Open item**: a `sum` reduction wants
  the series route, or a window that stops short of the run's end.

  **CLOSED for the marker, 2026-12-11/12, and the "cannot say" above was wrong.** The two exports
  compared in that sentence are exactly what makes it decidable: a row whose `Max Time` *equals*
  the run's `-duration` has counted the marker, a row whose `Max Time` stops short has not.
  `header_value()` now subtracts it on that test, which needs the run's `-duration` - so
  `nl_stage_header` records it as `#@duration` and a staging file written before that record falls
  back to the old arithmetic rather than guessing. `eth-coax-collisions` was re-captured for the
  record (its case notes, section 12): the correction moved exactly its six `sum` keys, by one mean
  sample each, no `mean` key by anything, and no verdict. Verified against the series of the same
  run on all ten keys, where `Sample Mean x (# elements - 1)` is the sum of the rows the clip kept,
  exactly. What stays open is the **other** bias of these two, the pre-window sample the lower clip
  keeps: its value is inside every number and nothing in a summary export can take it out. Section
  21 has the measurement, including the detail that the clip keeps exactly one row at the `Min
  Time` instant even when several share it.

And one trap that cost half an hour: **`op_cvov -m <name>` can export nothing at all, silently.**
The same result container copied under four names converted for `NLCOL-load2-s1` and for
`NLCOLt1`, and produced no file, no message and exit status 0 for `NLCOL-t1` and `NLCOL-tt`. The
names that work are the scenario's own `net_name` plus a suffix, and a bare name with no hyphen;
a two-part name whose first part is not a scenario comes back empty. `fetch_reference.sh` builds
`${net_name}-s${seed}` and is therefore on the working side of this, but a conversion run by hand
is not.

### The window edge: 25.6 % of the write instants in this run would have lost their sample

Two of the four compared numbers are sums of writes over a window, and one of them - `s0`'s offered
load - has a write sitting exactly on the window's edge. (The other sum, `s1`'s received traffic,
is written 121.05 us after the generator fires, so its edge sample sits comfortably inside and its
in-window count is 18000 in the raw text as well.) That edge is worth a subsection, and the first
write-up of it got both the direction and the size of the hazard wrong. Corrected, with every
figure measured on the staged seed-1 series:

`s0`'s frame at the window start is printed by the reference's converter as

    9.999999999999831    1000

- 0.169 ps *below* the measurement window's start of 10 s, because the converter's times carry the
drift of repeatedly adding 0.01 s in double precision. Taken at face value that row is outside the
half-open window `[10, 100)`: the raw text would hold **17999** rows, its sum would be 8 999 000,
and `sum-per-time` would read **99988.9** against our 100000 - a relative difference of 1.1e-4
against a declared band of 1e-7, a failure by three orders of magnitude.

It reads 100000 because a printed instant becomes a `SimTime`, int64 **picoseconds**, through
`SimTime::from_seconds`, which is `llround(s * 1e12)`: the rounding is to the NEAREST picosecond.
So the inclusion rule is not "any instant below the edge is out" but **"an instant is included
whenever it is no more than 0.5 ps below the edge"**, and the margin here is 0.5 ps against a drift
of 0.169 ps - a factor of three, not a coin flip. 0.17 ps the *other* way (0.17 ps above 10 s)
would have been inside too, so the sentence this subsection used to end on - "had the drift been
+0.17 ps instead of -0.17 ps, this case would have reported a failure" - was wrong in both
direction and magnitude.

**The real hazard is much bigger than one sample, and 0.5 ps does not cover it.** Taking all 9990
of `s0`'s write instants in the staged seed-1 series and subtracting the exact decimal
`0.1 + k/100` from each printed value:

| measured over 9990 write instants | |
|---|---|
| drift envelope | **-4.164 ps .. +14.248 ps** |
| printed more than 0.5 ps early (so *not* rescued by rounding) | **2558 of 9990 = 25.6 %** |
| the instant at 10 s | -0.169 ps (included, margin 0.331 ps) |

Concretely, of the nine whole-second warm-ups a case might have picked, three would have dropped
their edge sample: 50 s (printed `49.999999999998622`, -1.378 ps), 60 s (-3.368 ps) and 70 s
(-1.094 ps). 20, 30, 40, 80 and 90 s would not. A 50 s warm-up would have made the offered-load
comparison read 99980 against 100000 - 2e-4 against a 1e-7 band. So the pass at `warmup_s = 10` is
a factor-of-three margin on one instant, not the "sub-picosecond coincidence" the first write-up
described, and nothing about picosecond rounding makes a window edge on a write instant safe in
general.

**Two things were changed because of this**, neither of them a number:

1. **The design rule, restated as what it is.** A window edge must never coincide with a source
   write instant: it is the only place where a few picoseconds of the reference's own clock drift
   decide a whole sample. `warmup_s = 10.005` with `interval_s = 0.01` satisfies it. For a case
   whose numbers are *sums or counts* there is a second half to the rule - the window length must
   stay a whole number of source intervals, or the sum stops being exact: `[10.005, 100)` holds
   8999 writes over 89.995 s and reads 99994.4, while `[10.005, 100.005)` holds 9000 over 90 s and
   reads 100000 exactly. Offset the warm-up *and* the duration together. Section 8 carries this as
   a step.
2. **The reliance on rounding is now explicit instead of incidental.** `Window::edge_tolerance`
   (`sim/modules/validate/src/reduction.cpp`) snaps a sample whose instant lies within a declared
   tolerance of a window edge onto that edge - counted at `start`, not counted at `end`, so the
   window stays half-open and a partition of the time line still counts every sample exactly once.
   `build_reference` sets it to **1 ns** for reference series only (`kReferenceEdgeTolerance`),
   which is 70x the measured drift envelope above and seven orders of magnitude below any sample
   spacing a case uses; our own series keep a tolerance of zero, because our sample instants are
   exact picosecond counts and a sample near an edge really is near it. It is recorded in the
   captured file as `meta edge-tolerance`, and re-deriving `opnet.ref` from the ten staging files
   with it in place reproduces every `value` and `sample` line unchanged - it decides nothing
   today, which is the point: it decides the same thing next time.

The coax case's own window is **not** moved. The ten captured runs are reduced over `[10, 100)`
and re-windowing them would mean re-running the reference side; the numbers as they stand are
right, the 0.331 ps margin is now measured rather than assumed, and the 1 ns tolerance covers the
whole drift envelope of this run with 70x to spare. The next case gets the offset warm-up.
(The frame delay and the attempts-per-frame comparisons were never exposed to this: both are means
of a constant, so one sample more or less cannot move them.)

What it establishes, and what it does not, is in `sim/docs/ethernet.md` section 7. The short form:
it pins the frame geometry (counting the 64-bit preamble or not - 144 bits of header instead of
208 - would have shown as a 6.4 us difference on a 121.05 us quantity),
the span of the delay statistic, the tap-to-tap propagation, the two load statistics' definitions,
losslessness across a bus and the reception filter - and it exercises none of the contention
machinery, because at this operating point there are no collisions. The loaded point is the next
case and needs no new tooling: the scenario builder takes the interarrival as an argument.

Of the three obstacles written up on 2026-12-09, **none remains**. E-V2 (only global statistics can
be captured) and E-V3 (the probe route aborts the run) were withdrawn on 2026-12-10, and E-V1 (no
comparable scenario) is closed by section 13: the scenario was written as a program.

Caveats recorded in the reference files themselves:

* the ALOHA closed form assumes a Poisson offered process on the wire, while the real one is a
  superposition of 120 renewal processes whose gaps carry a hard minimum of one packet time,
  perturbed at order `G/N`. The bias is now MEASURED on the reference capture rather than
  estimated: it is inside the standard error at `G = 0.25` and `G = 0.5` (0.48 and 0.42 se of the
  24-run mean on the loss ratio) and is `+0.0009` on the loss ratio and `-0.65 %` on the accepted
  count at `G = 1`, which is 2.5 se and about a quarter of that load point's band. The closed form
  also carries a self-exclusion factor `G(N-1)/N`, because a station's own packets are serialised
  by its transmitter and cannot destroy each other; the capture resolves that factor against the
  textbook `N -> infinity` form at the two lighter loads. The case therefore tests the collision
  mechanism and the vulnerability period to a few tenths of a percent, not the ALOHA formula to
  arbitrary precision.
* the M/M/1 estimators are unbiased only asymptotically; the 200 s warm-up and 1800 s window leave
  a residual transient well inside the bands. The two wide bands (sojourn time and mean number in
  the system) are sized as three standard errors plus that measured bias, which is 5% relative for
  both: each establishes equivalence only up to an error of 2.7% and refuses one above 5%, and both
  pass today with a 1.5x margin on the TOST threshold. The sizing argument, with the numbers, is a
  `meta bands` line of the reference file.
* the bus case runs in a single partition by construction (all taps are at the same position, so the
  lookahead between them is zero and the partitioner must keep them together). Multi-partition
  determinism is covered by the other two cases, by a four-link variant of the point-to-point case
  and by a four-chain variant of the M/M/1 case (section 7).

### Simulator-vs-simulator, 3: `tcp-transfer`

Ten seeds on each side (the same list, so the samples are paired), window [0.5, 15) s, our side
through the runner in `src/case_tcp_transfer.cpp`, the reference side through
`-probe NLTCP-xfer`. Eight statistics, eight passes - which is **six independent quantities**,
because the window throughput is the client's byte sum divided by the window length, reduced from
the same samples on both sides, and the two byte sums are the same stream counted at the two ends:

| statistic | reduction | reference | ours | difference | band |
|---|---|---|---|---|---|
| `client.tcp` `TCP.Traffic Received (bytes)` | sum | 584008 | 584008 | 0, bit-identical | 0.5 |
| `client.tcp` `TCP.Traffic Received (bytes/sec)` | sum/time | 40276.413793103449 | the same | 0, bit-identical | 1e-6 |
| `server.tcp` `TCP.Load (bytes)` | sum | 584008 | 584008 | 0, bit-identical | 0.5 |
| `server.tcp` `TCP Connection.Sent Segment Sequence Number` | count | 405 | 405 | 0, bit-identical | 0.5 |
| `server.tcp` `TCP Connection.Sent Segment Sequence Number` | max | 840360 | 840360 | 0, bit-identical | 0.5 |
| `server.tcp` `TCP Connection.Congestion Window Size (bytes)` | max | 70622 | 70622 | 0, bit-identical | 0.5 |
| `(global)` `TCP.Delay (sec)` | max | 4.9649520000000376 s | 4.9649520000000003 s | 3.7e-14 s, -7.5e-15 relative | 1e-10 s |
| `client.app` the transfer's response time | mean | 5.6807449998710746 s | 5.6807439999999998 s | 1.0e-6 s, -1.8e-7 relative | 1e-5 s |

Six of the eight are bit-identical and take the exact `|d| <= Delta` branch; the two times take
TOST, because the reference side has a spread there (8.31e-8 s of standard deviation on the
response time) while ours has none. Beyond the reductions, the two trajectories were compared
sample by sample: the server puts out the same 405 segments with the same sequence numbers - all
405 values, 0 mismatches, each instant within the 1.0887e-6 s service overhead, and **that claim
was false until 2026-12-10**: the 405th differed by one and the `count` reduction could not see
it (issue 16, below). The
SYN-ACK leaves at 1.0254080 s on both sides, the standalone acknowledgement of the request leaves
at 1.2 s exactly on both sides (the absolute 200 ms delayed-ACK clock grid), and the congestion
window runs 2920/4380/5840/... in 1460-byte steps 24.112 ms apart to a peak of 70622.

**Four differences have come out of this case. Three were found by the capture; the fourth was
found by an independent review three days later, INSIDE a compared number, and it is the one to
read first.** Issue **16** of `sim/docs/tcp.md`: the segment that acknowledges the peer's FIN
while our own FIN is unacknowledged went out as a pure ACK one past the FIN, where the reference
re-sends the FIN itself at the FIN's own sequence number. Our last segment's sequence number was
therefore one higher than theirs on both connections and on every seed - and the case passed 7/0
anyway, because the reduction it compared on that series was `count`, the only reduction of it
that cannot see a sequence number. The model now follows the reference (that is a deliberate
deviation from RFC 793 §3.9, recorded in `spec-tcp.md` §13 item 22), and the case compares `max`
of the same series so the quantity cannot hide again. **The rule this produces for every case in
this document: for each compared series, name the property the chosen reduction cannot see, and
compare a second reduction that can.** A `count` sees a segment that should not exist; a `max`
sees a segment numbered wrongly; neither sees the other.

The first of the capture's three is in a property no
reduction of this case looks at except the two it deliberately avoids: our model writes `TCP Connection.Congestion Window Size (bytes)`
once more than theirs, at connection establishment, with the initial window. Their series has 208
samples beginning at 4380; ours has 209, beginning at 2920, and the 208 after that are identical.
So `count` is high by exactly 1 and `mean` by -0.456 % here (their mean is 61285.918269230766
over 208 samples, ours 61006.65550239234 over 209), while `max`, `min` and `last` are
untouched - which is why the case compares `max` and says in its notes why not the other two. It
is written up as issue **14** in `sim/docs/tcp.md` with its smallest reproducing scenario. Exactly
like E-V5 on the coax case, it is a *shape* difference that only the series shows, which is now
twice that this lesson has paid.

**A second difference came out of a statistic the case does not compare at all**, and it is the
more interesting one: issue **15** of `sim/docs/tcp.md`. The sender's round-trip-time estimator
agrees exactly - `TCP Connection.Segment Round Trip Time (sec)` at the server is 16 samples with a
mean of 0.32819923635911075 s on *both* sides, to all seventeen printed digits - but the client's
series has 2 samples where theirs has 1. The extra one is written when the server acknowledges the
client's FIN, and its value is exactly `(1 - rtt_gain)` times the previous estimate, which is what
a sample of **zero** produces: our `rtt_update` takes the elapsed time in whole slow-timer ticks
(granularity 0.5 s) and a FIN acknowledged 50.752 ms later is 0 ticks. So a measurement of zero
drags the smoothed estimate and the RTO down by the full gain. Nothing this case compares is
downstream of it, which is exactly why it is worth recording: the only reason it was seen is that
the two series were laid side by side rather than reduced.

**The third is a write-count difference too, but NOT the same shape as the first**, so it is
recorded inside issue 14 with its magnitudes rather than numbered. Measured over all ten seeds of
both sides (not one, as it first said): the reference writes `TCP Connection.Flight Size (bytes)`
871 times at the server against our 609 and 482 times at the client against our 3, while the
maximum is 64240 and 512 bytes on both sides exactly - so the peak amount of unacknowledged data
agrees and only the write frequency differs, by -262 and -479 rather than by the +1 of issue 14.
The cause is the write points: the reference also writes it at the end of its send-buffer
processing, which fires on a reception that sends nothing. The global `TCP.Segment Delay (sec)`
is a fourth write-count difference of the same kind, 616 samples against our 617, and ours equals
the 405 + 212 segments the two sides sent. None of them is in the comparison because a captured
entry needs a sample series and these were exported only as summaries; one more conversion per
seed fixes that and is the obvious addition to the next capture.

The procedural lesson: **export every statistic the two sides both register, not only the ones the
case compares.** This capture carried seven patterns - eight compared statistics now reduce from
them, since two reductions of one series are compared - and a
`-vector_header` summary of every run. The summary is what found these - it costs one conversion
per seed, it lists every statistic with its sample count, mean, variance, minimum and maximum, and
a count that differs by one between the two sides is visible in it at a glance. Its limit is
visible here too: a summary cannot say WHICH sample differs, which is why the fourth difference
needed the series and why the series is now reduced two ways in the case itself.

### What this case cost us: three things our side had wrong, and no test of ours could have said so

This is the most useful thing in this section, so it is written down in full. Before the capture,
this case's transfer time was 5.4043840 s against the reference's 5.6807450886677451 s - a 276 ms,
4.9 % disagreement that looked exactly like a congestion-control difference. None of it was.

1. **The propagation delay was applied twice.** The runner's IP relay added it to the delay it
   handed `op_pk_send_delayed`, *and* the stream connecting the two relays carried it as the
   stream delay, where it is also the parallel engine's lookahead. The one-way delay was
   therefore `serialisation + 2 * prop_delay_s`, so the scenario ran a 100.7 ms round trip while
   declaring 50.4 ms - and a doubled round trip makes slow start take twice as long to fill the
   pipe. Found by comparing one number: a SYN's one-way delay, 50.352 ms here against 25.408 ms
   there.
2. **The reference's wire carries 7 bytes more per frame than we modelled.** The case had reasoned
   that a PPP interface adds nothing below IP, so the frame is `20 + 20 + payload`. Measured from
   the reference's own `TCP.Segment Delay (sec)` series: an unqueued SYN is 51 bytes, an unqueued
   full data segment 1507, two back to back 3014 - all 7 bytes per frame more. Then confirmed
   independently in the installed library, where `IPC_PPP_HEADER_SIZE_BITS` is 56. Over 401 data
   segments that is 22.456 ms of serialisation the reference pays and we did not.
3. **Their server's service time is not zero.** The case had assumed it was, and said so. Measured:
   the request reaches the server's application at t = 1.080664 s and it hands all 584008 bytes to
   TCP at t = 1.6646650886677068 s, i.e. 1e-6 s per byte of the file (0.584 s) plus an overhead of
   1.0887e-6 s drawn from their generator. And it is not a pure offset: 0.584 s outlasts the 200 ms
   delayed-ACK clock tick, so the server acknowledges the request with a **segment of its own**
   instead of letting the ACK ride on the first data segment - one whole segment in the count, 405
   where the case's own arithmetic had predicted 404.

All three are parameters of the SCENARIO rather than of TCP, and fixing them is not tuning a model
to match: the first was a defect against the case's own declared parameter, and the other two are
quantities measured on the reference side and then reproduced, each with its measurement recorded
in `analytic.ref` and in the case notes. The `tcp` module was not touched. The one thing that was
deliberately NOT reproduced is the 1.0887e-6 s service overhead, because it is a draw of their
random number stream rather than a protocol behaviour - and it is the entire residual of the
compared response time, which is why that one band (1e-5 s) is sized from a measured
non-correspondence while the band on the quantity free of it (`TCP.Delay` max, 1e-10 s) is sized
from the arithmetic alone and is 1e5 times tighter.

The general lesson is the one this whole document exists for: our side had been self-consistent
and wrong about all three for as long as the case had existed, its own tests passed, and its
analytic reference agreed with it - because the analytic reference had been derived from the same
three assumptions. A closed form checks arithmetic. It cannot check a premise.
### Simulator-vs-simulator, 4: a switched LAN

`eth-switched-lan`, captured 2026-12-10. Ten seeds on each side (1, 9001, 17001, ..., 73001 - the
same list, so the runs are paired), window [10.0005, 100.0005) s, our side through `EthBuilder`,
the reference side through `-probe NLSW-lan4` with `capture mode "normal"` on every probe. What
the ten seeds are, and are not, is measured below: at this operating point the seed is **inert**,
so they are ten reproductions of one observation, not ten replications.

| statistic | reduction | reference | ours | difference | band | verdict |
|---|---|---|---|---|---|---|
| `(global)` `Ethernet.Delay (sec)` | mean | 0.00024459999999876112 s | 0.00024459999999997824 s | 1.21713e-15 s, +4.976e-12 relative | 3e-14 s | pass |
| `s0.mac` `Ethernet.Load (bits/sec)` | sum/time | 100000 | 100000 | 0, bit-identical | 1e-7 | pass |
| `s1.mac` `Ethernet.Traffic Received (bits/sec)` | sum/time | 100000 | 100000 | 0, bit-identical | 1e-7 | pass |
| `sw.mac_1` `Ethernet.Load (bits/sec)` | sum/time | 120800 | 120800 | 0, bit-identical | 1.208e-7 | pass |
| `sw.eth_switch` `Bridge.Traffic Forwarded (packets/sec)` | sum/time | 400 | 400 | 0, bit-identical | 1e-9 | pass |
| `sw.eth_switch` `Bridge.Traffic Forwarded (bits/sec)` | sum/time | 483200 | 483200 | 0, bit-identical | 4.832e-7 | pass |

Both sides are deterministic again - all ten runs of each give the same number to the last bit -
so the verdict takes the exact branch (`|d| <= Delta`) and no t-test is involved.

**The ten seeds are not ten replications, and that is measured rather than argued.** Stripping the
provenance header from the ten reference staging files leaves ten byte-identical bodies - one md5
for all ten, every sample line of all six vectors included - and the files differ only in the
seed, the date and the seed inside the recorded command. On our side the ten runs are identical in
the same strong sense: 950166 events each, and `netlab-validate run-stats eth-switched-lan --seed
<s>` prints a byte-identical statistic listing for every one of the ten. So the seed reaches
nothing either side samples, and the honest statement of the sample size is **one distinct
observation per side, reproduced ten times**. What the ten runs establish is that the two
pipelines are reproducible end to end (the same scenario, converter, parser and reduction, ten
times); what they cannot establish is any confidence interval, and the case claims none - the
verdict is a single comparison of two deterministic numbers against a band derived from
arithmetic. `opnet.ref` carries that statement as a `meta seed-sensitivity` line, and
`test_cases.cpp` pins it in both directions: every statistic's ten samples must stay bit-identical,
and the meta line must be there, so a recapture that produced real spread would force the claim to
be rewritten instead of quietly inheriting this one. The harness's rule (section 2) is satisfied -
n >= 2 with zero variance on both sides takes the exact branch - and it is satisfied for the right
reason, not by accident.

**Six statistics, but not six independent numbers.** Each of the six is measured on a different
object and reaches a different code path, which is the point of comparing all six; but as
*numbers* the reference values carry two independent scales, one time and one rate. 244.6 us is
the time. The other five are 400 frames/s through the switch times a known constant: 1000 bits at
the station MACs (100 kbit/s offered and 100 kbit/s received), 1208 at the port MAC (120.8
kbit/s), 1 and 1208 at the bridge (400 /s and 483.2 kbit/s). The case's own tests assert those
ratios on the reference's numbers (1208/1000 and 1208 to within 1e-12), so the relations are
checked rather than assumed - and the claim to make from the table is "six statistics on five
objects agree, and they are consistent with one frame rate and one delay", not "six independent
quantities agree".

**No compared number disagrees**, five of the six are bit-identical, and what the six together pin
is the part of the stack the coax case cannot reach: the store-and-forward delay (two transmissions, two
propagations and exactly one relay service time: 244.6 us, and a cut-through or a per-hop delay
would be 121.3 us), that a bridge port does **not** restart the delay statistic, that `Load` counts
a payload at the station MAC and a whole frame at the switch's egress port MAC (the ratio
1208/1000, so the two sides agree which object owns the MAC header), and that the filtering
database forwards exactly one copy per frame (flooding would treble the 400 /s).

**The delay difference is the same arithmetic the coax case quantified, and this capture confirms
that derivation independently.** The reference's 36000 in-window samples take exactly **four**
distinct values, one per binade of `t`:

| submit instant | printed delay | samples in [10.0005, 100.0005) | offset from 2.446e-4 | as a fraction of ulp(t) |
|---|---|---|---|---|
| t in [10, 16) | 0.00024460000000026 | 2399 | +2.60e-16 | 0.15 |
| t in [16, 32) | 0.00024459999999848 | 6400 | -1.52e-15 | 0.43 |
| t in [32, 64) | 0.00024459999999493 | 12801 | -5.07e-15 | 0.71 |
| t in [64, 100) | 0.00024460000000204 | 14400 | +2.04e-15 | 0.14 |

Their count-weighted mean is 0.00024459999999876031, which reproduces the captured number to
8e-19 (the remainder is summation order). So a sample is again the difference of two absolute
simulation times held as doubles, constant through a binade, and bounded by `ulp(t)` - the largest
deviation here is 0.71 ulp(t) against 0.72 in the coax capture, measured on a different statistic
of a different process model. The band is therefore `2 * ulp(duration_s)` = 2.84e-14, declared
3e-14 **before** the capture was looked at, and the measured difference clears it by 24.6x. Ours
sits 2.2e-17 below the exact closed form and the reference 1.2e-15 below it, so the two bracket
the theory from the same side the coax pair did.

**One real difference did come out of this capture too, and again it is a property of a statistic
that no reduction of this case looks at**: the station MAC's `Ethernet.Traffic Received (bits/sec)`
carries **three** rows per received frame on the reference side (the value and two zeros, all at
the same instant) and two on ours. `sum` and `sum-per-time` are identical, `count` differs by 1.5x
and `mean` by 50 %. It is written up as issue **E-V7** in `sim/docs/ethernet.md`, and it is a
defect of ours against our own spec, which already asks for the extra zero. **Fixed 2026-12-10**,
with one condition the spec row did not carry: the installed model writes the extra pair inside its
decapsulation branch, so a switch port relaying a data frame keeps two rows and only a station - or
a port handing a BPDU up - gets three. That is the second
time the *shape* of a statistic disagreed while every reduction the case compares agreed, which is
the lesson of E-V5 repeating itself: a capture should always be read as a series before it is
reduced.

**And a third one, smaller still**: their station and switch-port MAC rate vectors end with a pair
of zeros at exactly `t = duration` and ours end at the last real write (issue **E-V8**). It is
outside the half-open window and inert for every reduction here; one extra VM batch of two 10 s
runs showed that it is an end-of-run flush of those statistics and not an artefact of the 100 s
run geometry, and that the bridge's own rate statistics do not do it. With E-V7's extra row it
accounts for every row of difference between the two sides' series, with nothing left over.
**Fixed 2026-12-10.** Reading the installed model showed the flush is one more call of its shared
rate-statistics helper with an empty packet, so it writes two zeros to the four bit-counting
variants - the measured part - and a phantom 1.0 to the four packet-counting ones, which were never
probed. We reproduce both; the half-open window keeps either out of every compared number, and that
is now an assertion in `sim/modules/ethernet/tests/test_stat_shape.cpp` rather than an argument.

**What this case does NOT compare, measured rather than assumed.**
`Bridge.Traffic Filtered (packets)` is registered by both sides (identically named, local, on the
dispatch's module) and probed on the reference side, and in this scenario **neither side ever
writes it**. Two independent exports of a 15 s run say so: the summary row exists with every
numeric column - element count included - **empty**, which is one of the three "registered but
never written" shapes `build_reference` refuses by name (section 12); and the series export of the
same vector holds `Number of values 2`, which is one `Undefined` row at t = 0 and the `Vector end`
terminator, i.e. **zero samples**. The series is the stronger evidence and is why it was worth
exporting both. On our side the run directory held no vector for it at all until 2026-12-12 and now
holds exactly the same one row with no value (section 22); the statistic is still not comparable,
because no reduction turns a no-value row into a sample and `build_reference` still refuses their
empty summary by name. The reason it is never written is structural and the same on both sides: a frame
is counted as filtered when its ingress port is Blocking, Learning, Listening or Disabled, or when
a VLAN ingress/egress rule rejects it, and a frame destined for the LAN it arrived from is
destroyed *without* being counted; with one station per port, every destination learned, every port
forwarding and no VLANs, none of those paths is ever taken. `Bridge.Traffic Dropped (packets)` is
**not** evidence either way here: the scenario's probe list carries no probe for it, so the
conversion that asked for it came back with a column header and no row - the "pattern matched
nothing" outcome, not a measurement. What would make the filtered count comparable is a different
scenario (a port held in Blocking by a second bridge, or a port-based VLAN that rejects a flow),
which is a different case with a different claim; `sim/validation/cases/eth-switched-lan.md` says
so and what it would cost.

## 7. Determinism

`netlab-validate determinism <case>` re-runs a case for 1/2/4 partitions × 1/2/4/8 threads (seven
requested configurations) and compares every per-seed number **bit for bit** - `std::bit_cast` to
`uint64`, not a tolerance, because the contract is bit-identical and a tolerance would hide exactly
the bugs this is looking for. The first difference is reported with the statistic, the seed and
both values.

**The gate reports the configurations that ran, not the ones requested.** A requested partition
count is an upper bound: a model whose objects must share a partition (a shared medium and its
taps) occupies exactly one however many are asked for, and the netmodel partitioner itself returns
k ≤ partitions groups. Every runner therefore reports the partition and thread count it really gave
the engine (`RunOutcome::partitions`), `check_determinism` labels each configuration with those and
de-duplicates them, and the printed line names them:

    eth-coax-bus-csmacd: identical numbers over 4 effective configurations (1p/1t, 1p/2t,
    1p/4t, 1p/8t), 3 of the 7 requested repeated one of them because the model cannot use
    that many partitions

(verbatim output of `netlab-validate determinism eth-coax-bus-csmacd`, 2026-12-10)

Before 2026-12-10 the coax runner dropped `rq.partitions` and the gate printed "1/2/4 partitions
and 1/2/4/8 threads (7 configurations)" for it regardless - three of those runs were bit-for-bit
repeats of another configuration, and the partition count never reached the engine. A gate that can
print coverage it did not run is worse than no gate, so this is pinned by a test.

The test suite runs this for the point-to-point case with four independent links (eight nodes, so
four real partitions), for M/M/1 (where the source's random stream and the queue live on different
nodes), for M/M/1 with **four independent chains** and for the shared bus.

The four-chain variant exists because the other three cannot find what this check is looking for.
`run_mm1` places chain *i* on partitions 2i and 2i+1 modulo the partition count, so with one chain
it only ever occupies two partitions however many are asked for (which the report now states
instead of leaving to this paragraph); the bus case is single-partition by construction; and the four-link point-to-point model has no randomness at all. Four chains give
four busy partitions, a cross-partition stream per chain and twelve independent random streams - a
*stochastic* model genuinely cut four ways, which is the risk the contract is about. The test also
asserts that the four chains produce different numbers, since a determinism check over identical
chains would pass for the wrong reason.

`ip-forward-chain` (section 14) is the *protocol* model in this list that uses the whole
sweep: a line of five IP nodes with a millisecond of lookahead on every link occupies all four
requested partitions, so its gate reports seven effective configurations rather than four, and
every one of them gives bit-identical numbers. It has no randomness either, so it complements the
four-chain M/M/1 variant rather than replacing it.

Separately, the point-to-point and M/M/1 cases declare 2 partitions and 2 threads, so the suite
that gates CI runs the parallel engine rather than only the serial one. Every number is
bit-identical to the single-threaded one - that is the contract - so it costs nothing in
confidence.

## 8. Adding a case

1. **Write a builder** in `src/runner.cpp`: a `CaseRunner` that, given a case, a seed and a
   partition/thread count, builds and runs the model and leaves a results run directory behind. That
   directory is the whole contract - the harness reads the statistics out of it and knows nothing
   else about the run, which is what keeps it independent of the front end. Register it in
   `builtin_runners()`. A case whose model is an `.nlm` file on disk needs no builder at all
   (`ModelKind::Nlm`, the `nlm` runner).
2. **Write the case** in `src/cases.cpp`: id, title, a description that says what the case proves,
   parameters, seeds, window, the statistics with their reductions, an equivalence band per
   statistic, and the hierarchical pattern that selects the same statistic on the reference side.
   Add the scenario to build in the reference simulator to `opnet_note`.
3. **Write the reference file**: `sim/validation/reference/<id>/analytic.ref`, with `meta` lines
   carrying the derivation, the caveats and the sizing argument for every band that is not set by
   numerical noise. Add the closed form to `closed_forms()` in `tests/test_cases.cpp` so the file
   and the derivation are checked against each other, and raise `--require-pass` in
   `CMakeLists.txt` by the number of statistics the case adds - that number is what stops the suite
   from passing with no evidence (section 10).
4. **Place the window off the source's write instants.** A window edge that coincides with a
   write instant is the one place where a few picoseconds of the reference simulator's own clock
   drift decide a whole sample, and 25.6 % of the write instants measured in the coax capture
   drift far enough to lose theirs (section 6, "The window edge"). So `warmup_s` must not be an
   exact multiple of a periodic source's interval - and for a case whose numbers are sums or
   counts, offset `duration_s` by the same amount, so that the window length stays a whole number
   of intervals and the sum stays exact: `warmup_s = 10.005`, `duration_s = 100.005` for a 10 ms
   source. (`eth-coax-bus-csmacd` predates the rule and documents its own violation; the 1 ns
   `kReferenceEdgeTolerance` protects a capture either way, but it is a net and not a design.)
5. **Choose the seed list so that it is a sample, and size it from the power you need.** Two
   rules, both measured (section 12.1 and 12.2):
   * **No arithmetic structure** in a case that has a reference scenario. The reference
     simulator's seeding is affine in the seed, so seeds on a ladder - evenly separated ones as
     much as consecutive ones - make its first draw of every run an arithmetic progression
     modulo the draw's support. `ValidationCase::validate()` refuses such a list unless the case
     fills in `seeds_arithmetic_ok` with the reason it cannot matter there, and the only honest
     reason is that every compared statistic is deterministic on both sides. Use a list fixed by
     something outside the project (`rip-convergence` uses pi's four-digit decimal blocks) and
     declare it in writing before the capture, so the history shows the order.
   * **Count the replications the band needs, before capturing.** For a statistic with spread,
     the equivalence test can conclude only while the observed difference stays below
     `band - t(0.95, df) * se(difference)`. Write that number down: `rip-convergence` shipped
     with 20 runs a side, where its 2.5 s band was decidable only up to a 1.05 s difference, and
     its verdict moved with the seed list until the sample was 60 (section 12.2). Fixing it by
     widening the band instead is forbidden - the band is the claim.
6. **Check it runs**: `netlab-validate run <id>`, then
   `netlab-validate determinism <id>`.
7. **Write the scenario on the reference side**, as a program - section 13 is the recipe and
   `nlcoax.em.c` the worked example. This is the step that used to block every case, and it is now
   the cheapest part: an EMA program, `op_mkema -m <base>`, run it, and both model files are in the
   simulator's model directory.
8. **Capture the reference numbers.** Besides `opnet_scenario` the case must say how that run
   records its statistics - `opnet_probe` (the probe list's base **name**, not a path) or
   `opnet_record_gstats = true` - because the batch runner records nothing without one of them.
   Prefer the probe route: it reaches local statistics too, and with `capture mode "normal"` on
   every probe it records every sample. Then `netlab-validate capture-reference <id>` writes
   `opnet.ref`, which takes precedence automatically. Capture into a staging root **outside** the
   repository and copy only `opnet.ref` in: the staging files are the reference simulator's own
   converter output. A captured file records the window and the run length it was reduced over
   (`meta window`, `meta case-duration`) and `run_case` refuses to compare against it once either
   has changed, so a window edit after a capture is an error with a message and not a quiet
   mismatch - re-capture, or re-derive the file from the staging text with `parse-export`.

A case that cannot run yet is written anyway, with `state = Pending` and a `blocked_by` saying what
it waits for; it appears in every report as `no-reference` with the reason, and its description must
say how to enable it. **No shipped case is in that state today**: `ip-forward-chain` and
`tcp-transfer` were the last two, and both are now compared against the reference simulator, which
is the argument for writing a pending case down rather than leaving it out. The mechanism stays -
the next case to be written starts there - and the end-to-end test of it
(`tests/test_endtoend.cpp`, "a pending case is reported but not run") now builds its pending case
in the test rather than borrowing an unfinished one from the catalogue.

## 9. Relationship to the command-line front end

The harness never shells out to a simulator binary. It links the engine directly and drives it
through the same sequence a front end would: load or build the model, instantiate it, partition it,
attach it to a kernel, run it, write a results run directory. The runner's only contract is that run
directory, which is what keeps the two independent.

`netlab_cli` does not exist on this branch yet, so the three built-in runners perform that sequence
themselves (`src/runner.cpp`). When the CLI module lands with a `run(model, seed, config) -> run
directory` entry point, the right change is to replace the bodies of those runners with a call to
it and to delete the duplicated sequence - not to add a new layer. The `nlm` runner is already
shaped like that call: a path, a scenario, a seed and a thread/partition count in, a run directory
out. No case definition, no reference file and no test has to change when that happens.

## 10. Reports and CI

`netlab-validate run [case...]` prints a text report and can also write:

* `--json <file>` - the full result: every per-seed value, both tests, the band, the verdict;
* `--ci <file>` - one tab-separated line per statistic plus `#counts` and `#verdict` lines, for a CI
  job to gate on with `grep`/`awk` and to diff between runs.

Two options turn a report into a gate: `--require-pass <n>` demands at least *n* passing
comparisons and `--no-reference-is-failure` demands a reference for every statistic of every ready
case. Both are off by default, so `netlab-validate run` reports rather than gates. Every
subcommand refuses an option it does not know (and accepts the `--name=value` form), so a mistyped
`--reference-root` can no longer make `capture-reference` write into the checked-in tree while
reporting success.

All three renderings are **byte-stable** for a given result - no wall clock, no paths, no container
iteration order, every number through one formatter - which is what makes the golden-file tests in
`tests/test_report.cpp` meaningful and lets a reviewer diff two reports. Exit status: 0 everything
compared passed (or there was nothing to compare), 1 a failure or an error, 2 only inconclusive,
3 the VM is unavailable, 64 a usage error.

`ctest` runs two targets: `netlab_validate_tests` (the unit, parser, golden and end-to-end tests,
with reduced variants of the cases) and `netlab_validate_suite`, which runs the real catalogue over
its full seed lists against the checked-in reference numbers. The second one is the test that would
notice a protocol regression, so it is in `ctest` and not only in a human's terminal.

The suite target passes `--require-pass 141`, and that number is load-bearing. A missing reference
file is not an error - the statistic becomes `no-reference`, which is the normal state of a case
whose scenario has not been captured yet - so without the gate a rename, a deletion, a typo under
`sim/validation/reference/` or a stale `NETLAB_VALIDATE_REFERENCE` in the environment would turn a
hundred and forty-one passing comparisons into zero and the test would still exit 0 having
compared nothing at all. A hundred and forty-one is the total of the statistics of the ready
cases that AGREE with their reference, and every term is RECOMPUTED FROM A RUN rather than carried
forward: `ptp-link-throughput-delay` 9 + `mm1-queue` 6 + `aloha-bus-collisions` 12 +
`eth-coax-bus-csmacd` 4 + `eth-switched-lan` 6 + `ip-forward-chain` 7 + `tcp-transfer` 8 +
`udp-app-throughput` 9 + `rip-convergence` 72 + `ospf-convergence` 8 = 141. It was 122 until the
captures of 2026-12-10: `aloha-bus-collisions` went from 2 compared statistics to 12,
`ptp-link-throughput-delay` from 2 to 7 and `mm1-queue` from 4 to 6, which made 139; settling
issue N-V2 on 2026-12-12 took `ptp-link-throughput-delay` from 7 to 9 and the total to 141.
Adding such a case, or a statistic to one, means raising it. `ospf-convergence` contributes all 8 of its statistics only because it has
a capture: three of them are counts of jittered Hellos, have no closed form at all
(`StatTarget::no_closed_form`) and could never pass against theory.
`eth-coax-collisions` is not in that total and not in that gate: it disagrees on purpose, and its
own ctest asserts its exact verdict instead (section 10 below, and the comment in
`sim/modules/validate/CMakeLists.txt`).

It counts **comparisons, not independent agreements**, and the two are not the same number: a
case may compare two reductions that are each other's arithmetic image. `tcp-transfer` does -
its window throughput is its byte sum divided by the window length, reduced from the same
samples on both sides - so its eight comparisons are six independent quantities. Both numbers
are worth stating when a case's verdict is quoted; the gate needs the first and a reader of the
verdict needs the second.

The suite's cost. Ten cases now run in `netlab_validate_suite` and an eleventh,
`eth-coax-collisions`, in a gate of its own, so the figure moved a long way during the 2026-12-10
integration. MEASURED on this machine, GCC 15 + ASan/UBSan, each one alone with the rest of the
suite idle:

| run | 2026-12-10 | re-measured alone, 2026-12-11 |
|---|---|---|
| `netlab_validate_suite` (the ten agreeing cases, full seed lists) | **572 s** | **1219 s** |
| `netlab_validate_case_eth_coax_collisions` (20 seeds x 30 s, two loaded segments) | **768 s** | **1256 s** |

Both roughly doubled between the two days, and neither is a regression in the simulator: the suite
grew because `aloha-bus-collisions` went from 2 statistics on one bus to 12 over three (about 190 s
of it), and both figures were taken while a dozen other agents were building and running validation
on the same machine, which the next paragraph puts a factor on. "Alone" here means no *other test of
this tree* was running, not that the machine was quiet.

Where it goes: M/M/1 (20 seeds x 2000 simulated seconds), `eth-switched-lan` (10 seeds x 100 s,
about 950 000 events per seed, 185 s of the total when it was measured alone on this branch),
`rip-convergence` (60 seeds x 330 s) and the loaded coax case, whose 20 runs carry real contention
and are the single dearest thing in the tree. The earlier figures in this paragraph - 469 s for the
suite, and the 590/536/452 s and 475/347/320 s it cost inside a full `ctest -j4` on GCC and
Clang - were measured when the suite held five cases, and are kept only as the record of how the
number grows: a ten-seed, 100 s case costs about 185 s of it. The machine is shared with other
agents and the figure moves with their load by a factor of about 1.5, so the number to plan against
is about 1.5x the largest seen.

The `TIMEOUT` on both tests was raised from 2400 s to **5400 s on 2026-12-11**, because the
figures above were taken with each test run *alone* and `ctest` does not run them alone. Under
`ctest -j4` the two start together and then share the machine with the other agents - about 30
concurrent `netlab-validate` processes when this was measured:

| test | alone (GCC) | concurrent under `ctest -j4` |
|---|---|---|
| `netlab_validate_suite` | 1219 s | **1925 s** Clang / **1526 s** GCC |
| `netlab_validate_case_eth_coax_collisions` | 1256 s | **2276 s** Clang / **1709 s** GCC |

2276 s is 95 % of a 2400 s budget. The Clang pair passed at those times; on the same tree under
GCC both were *killed* at 2400 s, both then passed when re-run one at a time (1219 s with
`summary: 132 pass, 0 fail, 0 inconclusive, 0 without reference, 0 error`, and 1256 s matching the
collisions gate's exact line), and both then passed concurrently again at 1526 s and 1709 s once
the budget was 5400 s. That spread - 1526 s to over 2400 s for the same test on the same tree - is
itself the measurement: the figure is set by what the other agents happen to be doing. So the claim
this paragraph used to make, "about 4x of headroom and the collisions gate about 3x", was an
artefact of measuring alone; concurrently the worst case left 1.05x. A contention case is exactly
the test whose runtime moves most with the load, which is why it was the one with none left.
5400 s is 2.4x the measured 2276 s and about 4.3x a quiet-machine run. **No assertion, band, regex
or pass criterion changed**: this is the wall-clock allowance only, and a timeout is a statement
about the machine rather than about the simulator. The comment in
`sim/modules/validate/CMakeLists.txt` that used to say "about 90 s" was ~5x wrong even before any
of these cases were added, and it now carries all of these measured numbers.

Why the seed lists are paid in full: a comparison is PAIRED against the reference runs, so the
harness runs the case's own seed list on our side whatever the seed does to the numbers (for five
of the cases it does nothing at all - the seed is inert on both sides, section 6 - and the list
proves reproducibility instead). `netlab-validate determinism` on any of these cases pays the same
list over seven requested configurations, which is why every determinism gate lives in
`netlab_validate_tests` on reduced variants rather than in the suite.

## 11. Known gaps

* **Nine modules have no case at all, and now have a specification each** (section 6, "Nine modules
  with no case at all"). Coverage is not fidelity: `bgp`, `eigrp`, `isis`, `mpls`, `multicast`,
  `arp`, `atm`, `framerelay` and `wireless` are pure coverage today, and nothing in the eleven cases
  below touches any of them. The specifications say what each comparison would be, which statistic
  each side registers under which exact name, and - for the four that are blocked structurally -
  what has to be built before the case can exist. Two of the gaps they name are not about any one
  module and belong here: **no convergence-duration comparison is possible for any routing protocol**
  until the reference's shared routing-convergence package's quiet-period rule is measured, and
  **no radio comparison is possible at all**, because nine of the fourteen WLAN pipeline stages are
  protocol-specific overrides whose sources are not in the extracted library and are not anywhere on
  this machine.
* **Every one of the eleven ready cases now has an `opnet.ref`.** The last three were captured
  on 2026-12-10 and -11: `ptp-link-throughput-delay` (section 18), `aloha-bus-collisions`
  (section 19) and `mm1-queue` (section 20). What is left is not capture but RE-capture, and it
  is the next bullet: two of the eleven still sit on an arithmetic seed list. The naming
  questions that used to block these three are settled and written down - the link statistic's
  direction suffix in section 18, and the M/G/1 case's five names by exporting the summary of one
  run before any pattern was written, section 20.
* **The TCP comparison covers one operating point only, and it is the lossless one.** Fast
  retransmit, fast recovery, the RTO timer, SACK and the whole duplicate-acknowledgement path are
  untouched by it: nothing is lost, so neither side writes a single `TCP.Retransmission Count`
  sample - which is measured on both sides rather than assumed, and is also why that statistic is
  not in the comparison (a reference number has to come from a sample, and there is none). A
  deterministic-loss case needs no new tooling: the installation ships a `tcp_traffic_analyzer`
  node that discards segments by arrival sequence number, and our `tcp` module has a drop hook in
  its own test harness. The loss pattern must be deterministic - a fixed drop at a fixed segment,
  never a random one - or the comparison measures the two generators.
* ~~**The coax comparison covers one operating point only**, and it is the collision-free one.~~
  **Closed 2026-12-10 by `eth-coax-collisions`**, which compares two loaded operating points and
  found that the contention machinery did NOT agree (issue E-V6 in `sim/docs/ethernet.md`): our
  collision count was 6.5x lower than the reference's at both loads and our loaded-point frame
  delay 2.6x smaller, while the offered and carried traffic agreed to 0.3 %. **E-V6 was fixed on
  2026-12-11**, and the case reads 4 pass, 0 fail, 6 inconclusive since the seven-state deference
  model of 2026-12-17, with the loaded-point frame delay about a tenth low as the one residual -
  **the deference model's own shape was tried against it and did not close it** (case notes
  section 13; `sim/docs/ethernet.md`, E-V6). The deference TIMER is still not compared -
  `Ethcoax.Deference Time (sec)` exists on both sides, is now computed the way the reference
  computes it, is the first statistic to add to that case, and is also the measurement that would
  separate two of the three candidate causes of that residual - and neither is the jam, which no
  statistic exposes directly.
* **The switched-LAN comparison needs a switch that is never busy**, so nothing that needs a
  *busy* bridge is compared: the case is built so that the relay is idle when every frame arrives,
  which leaves the bridge's per-port queues, its queueing delay and its buffer usage untouched -
  and those are the statistics our own module does not implement yet (`sim/docs/ethernet.md`
  section 6), so that comparison needs the model extended and is not a parameter change.
* **No captured comparison reaches a queue of the IP forwarding path.** The forwarding-CPU queue,
  the output interface queue, a QoS discipline and a drop are all untouched: `ip-forward-chain` is
  deliberately below the point where anything waits (21.1 % of a link, 0.05 % of a forwarding CPU),
  which is what makes its numbers exact and its disagreements unambiguous.
* `ip-forward-chain` compares no `time-average` reduction. The series evidence (section 14) says
  the rate statistics' shape agrees, so it would pass, but that is evidence about the series and
  not a captured comparison.
* **No captured comparison reaches our per-hop serialisation.** `ip-forward-chain` folds it into a
  constant stream delay, because the process engine has no transmitter module, so the framing and
  the bit rate of a hop enter our side as parameters and 99.86 % of its compared delay is that
  constant (section 14). The missing tooling is a transmitter model (or a per-hop output queue);
  until it exists, a captured case can compare the *number* of hops and services but not the cost
  of one, and our side's framing is pinned by a unit test instead
  (`sim/modules/ip/tests/test_ppp_framing.cpp`). This is also what stands between us and the
  loaded operating point on the link.
* **`ospf-convergence` compares one disturbance, and it is the one whose cause is known.** The
  bring-up cascade is outside its window and the two sides disagree about it (issue O-V2 in
  `sim/docs/ospf.md`); no shared segment means no DR/BDR election has been compared; and no
  reference-side export of the OSPF *routing table* or *database* has been opened yet, so the
  route count, the cost sum and the router-LSA count stay analytic-only (section 17).
* The export parsers and the command construction **have** now been run against the real tools
  (section 12), and were wrong in four places, all fixed: both body layouts, the meaning of
  `-ov_file`, the need for a narrowing pattern, and the probe route. Three of the open questions
  listed here before are settled:
  - ~~a `<string list>` preference does take one comma-separated value on the command line~~
    **WRONG, measured 2026-12-10 against a container holding four statistics** (section 13):
    `-vector_patterns` takes exactly ONE pattern per invocation, a comma-separated value exports
    nothing at all and says nothing about it, and so does a pattern with both a leading and a
    trailing `...`. The 2026-12-09 capture passed a single pattern, which is why it worked and why
    the wrong conclusion survived. A multi-statistic capture is now one conversion per pattern.
  - the base name handed to `-m` does pick up the run's `-DES-<n>` output set, as the help said.
  - the composition of a *global* statistic's hierarchical name is `<group>.<statistic>` with no
    node path - measured. So is the composition of a *local* one, but ~~`<network>.<node>.<group>.<statistic>`,
    with the annotation column reading "<node> of <network>"~~ **is the composition only when the
    probe names no module**, which is what the shipped probe files do and where that first reading
    came from. Measured on our own probe list, whose probes DO name a module:
    `<subnet>.<node>.<module>.<group>.<statistic>`, annotation "<module> of <subnet>.<node>" -
    sections 6 and 13, and `tools/opnet/README.md`. Writing the pattern without the module is the
    one mistake that makes it match nothing, and it cost one whole empty capture.
* The scalar text layout is guessed: the scalar parser is deliberately loose (name, then a number)
  and is the least trustworthy part of the module. The vector path is the one to rely on. (The
  module originally drove `op_cvos` here; reading the batch tools' help showed that a batch run
  never produces the `.os` container that converter reads, so the scalar mode now goes through
  `op_cvov -scalar`.)
* ~~The equivalence bands of the remaining pending case, and the statistic owners and names it
  uses, are placeholders.~~ **No case is pending any more**, so no placeholder band is left in the
  catalogue. What the two last pending cases taught is worth keeping: every one of
  `tcp-transfer`'s placeholders needed replacing, three of them by quantities measured on the
  reference side, and two of `ip-forward-chain`'s parameters were wrong in the same way
  (section 14). A placeholder is for writing the case down early; it must never be trusted until
  it is measured.
* ~~The reference side is not reachable at all while the in-VM poller is down, so none of the above
  can be settled from here.~~ **The relay is up, measured 2026-12-17**, and the gap it describes is
  closed for now: `netlab-validate probe-vm` reports `status available / the VM answered the probe`,
  and the installation's batch runner answers a `-help` through the relay. What the investigation
  found is worth recording, because the diagnosis it replaces was reached from the wrong evidence:
  the poller was indeed dead from some time on 2026-12-12 until the container restarted, but it was
  revived by that restart - the host rebooted on 2026-12-16 at 13:28 UTC with a kernel upgrade, the
  container came up with it, and **the poller autostarted and drained the backlog within eleven
  seconds**, executing a job that had sat in `in/` since 2026-12-12 15:26. There are **two**
  autostart hooks in the guest, not none: a copy of the poller in the user's Startup folder, which
  is the instance actually running, and a scheduled task registered to run at system start-up as
  SYSTEM, whose last run reports a non-zero result (it cannot reach the share as SYSTEM, so the
  Startup copy is what keeps the relay alive). The earlier reading of "nothing written since
  2026-12-12 11:57" came from the modification times of the batch files in `done/`, which a move
  preserves: those are **submission** times, not processing times, and they cannot show when a job
  ran. Everything downstream of a capture is exercised against a test double
  of the scripts and against hand-written staging samples, and the capture path refuses rather than
  guesses: a case with no statistic selection, a staging file with no seed, a reference with fewer
  than two runs, a summary export that was not clipped to the case's window, and a pattern that
  matches nothing or more than one statistic are all errors that name themselves.
* A case is one scenario at one operating point, and the case definition still has no sweep
  dimension. `eth-coax-collisions` gets two points out of one case by putting two independent media
  in one model, which is honest - both points are measured in the same run from the same seed, so
  the comparison between them is paired - but it does not generalise: it works because two coaxial
  segments share nothing, and it costs a statistic (the GLOBAL `Ethcoax.Delay (sec)` mixes the two
  segments and had to be dropped in favour of the per-station local one). A real sweep dimension is
  still the right answer for a curve of more than two points.

---

## 12. The first real runs of the reference simulator (2026-12-09, corrected 2026-12-10)

Until this date nothing in this project had ever run the reference simulator: its VM had no C
compiler, so every `op_runsim` ended in `sim_load_repos_load` ("Error encountered rebuilding
repository"). With Visual C++ 2005 (VC8) and the Windows SDK headers/libraries installed in the
VM, the simulator builds its object repository and runs. The facts below were MEASURED, not
guessed, and replace the corresponding guesses in section 5. A second session on 2026-12-10
re-measured them and **three of them were wrong**: `-probe` does not abort, the summary export is
not limited to 12 decimals, and a series body can contain rows that are not samples. Each
correction is marked where it belongs rather than quietly rewritten, because the wrong versions had
already been acted on. The raw exports are kept outside
this repository (`~/netlab-oracles/opnet/first-capture/`); only numbers and layout facts belong
here. Later captures are in `~/netlab-oracles/opnet/coax-lan-10seeds/` (ten consecutive seeds),
`coax-lan-spread-seeds/` (ten separated seeds) and `probe-route-fixed/` (the first local statistic
this project ever captured), each with a README recording its provenance.

### What was run
`op_runsim -net_name <project>-<scenario> -record_gstats TRUE -duration 300 -seed 1001
-ov_file <base> -log_file <base> -noprompt` on one of the simulator's own example scenarios
(a shared coaxial Ethernet LAN). 319,787 events, 300 s simulated, 0.09 s wall clock.

### Facts that change our tooling
1. **A batch run collects nothing by default.** Without `-record_gstats TRUE` the run produces an
   output-vector container with no vectors at all (our first run: 700 events, an empty export
   whose only line was the column header). `-record_gstats TRUE` records every global statistic
   regardless of probes and is the setting to use for a capture.
2. ~~**`-probe <name>` crashed the run**~~ **WRONG, corrected 2026-12-10 - see "The probe route"
   below.** `-probe` is a result-set *name*, not a path; given a path the run reports a recoverable
   error, completes and records nothing, and given a name it works and reaches local statistics.
   The "Invalid Memory Access" abort belongs to item 3 alone.
3. **`op_cvov -vector_data` crashes the same way when it is asked for every vector** and only
   works when `-vector_patterns "<statistic>"` narrows the selection. `fetch_reference.sh` must
   therefore always pass a pattern, and a case definition may not fall back to `*`.
4. `op_cvov -vector_header -vector_header_format HOSF#tT-vsmM` does work for all vectors at once.

### The layouts, as observed
Both exports are tab-separated with CRLF line endings.

**Numeric precision (measured 2026-12-10, replacing "12 digits after the point" for both forms).**
`-time_precision` and `-data_precision` take effect on **both** export forms; the converter's
documented default is 12 decimal digits, which is what an invocation that omits them prints. With
`-time_precision 17 -data_precision 17`:

| export | observed |
|---|---|
| `-vector_data` | 17 significant digits: `105.47965386024579<TAB>0.00005764472264502` |
| `-vector_header` | 17 significant digits: Sample Mean `0.45951314253055198`, `bus.utilization` `0.38155741993813314` |

The same summary row converted **without** the two options prints `0.459513142531` /
`0.381557419938` - 12 decimals. So the 12-decimal numbers recorded further down in this section
(`Ethcoax.Delay (sec)`: Sample Mean `0.002580822527`, Min Time `105.479653860246`) came from the
exploratory conversion of 2026-12-09, which did not pass the precision options; they are the same
quantities to 12 decimals, not a precision limit of the summary form. `fetch_reference.sh` passes
17 for both in every mode, so every capture made through it carries the full precision; the
precision options are now confirmed by measurement rather than assumed.

`-vector_header` writes one header row naming the columns, then one row per statistic. The format
letters map to the columns in this order:

| letter | column |
|---|---|
| `H` | Hierarchical Name |
| `O` | Annotation |
| `S` | Statistic |
| `F` | File |
| `#` | # elements |
| `t` | Min Time |
| `T` | Max Time |
| `-` | Sample Mean |
| `v` | Variance |
| `s` | Standard Deviation |
| `m` | Min Val |
| `M` | Max Val |

So `-` is the mean and `m` is the minimum value, which confirms the quirk section 5 recorded from
the tool's own help. Blank lines appear between groups of rows and are not rows.

A statistic that was never written still gets a row, and it comes in three measured shapes:

| shape | seen in |
|---|---|
| `# elements` = the number of objects that registered it, 0 in every other column | `-record_gstats TRUE`, e.g. `H323.Total Calls` with 11 |
| `# elements` = 1, every other column EMPTY | `-record_gstats TRUE`, e.g. `Ftp.Download Response Time (sec)` |
| every column empty, the count included | the probe route, 60 of its 315 rows |

`build_reference` refuses all three by name. The element count is deliberately **not** part of that
test: a summary export cannot distinguish "registered but never written" from "one sample of value
0 at t = 0", so a statistic in that position has to be captured as a series, where no samples and
one sample are different documents. A bucketed vector whose every bucket really is 0 is not caught,
because its Max Time is the end of the grid rather than 0.

`-vector_data -vector_data_format HOS#` writes, per statistic: one EMPTY line, then the preamble
lines `Hierarchical name`, `Object`, `Statistic`, `Number of values` (tab, then the value), then
the column header line `Sim time<TAB>Value`, then one `time<TAB>value` row per sample. Without a
format string the preamble additionally carries `Report`, `File`, `Start date`, `Start time` and
`Annotation` (the date and time print as `unspecified`). The parser must skip the leading empty
line and must not assume a fixed preamble length.

**A series body has two rows that are not samples** (measured 2026-12-10 on a probe-collected
vector; the ten event-driven global captures of 2026-12-09 contain neither, which is why the first
version of the parser rejected a valid export):

* a **bucketed** vector - what a probe collects - is a fixed grid of bucket times rather than a
  list of events. The example read end to end was 101 points three seconds apart over [0, 300] s.
* the LAST grid point carries `<time><TAB>Vector end`. It terminates the series and is not a
  sample. Anything after it is a parse error with a line number.
* a bucket that received no data in its interval carries `<time><TAB>Undefined`. It is not a sample
  of value 0 either, and reducing it as one would move every mean towards zero.
* an `Undefined` row is **not only** a bucketing artifact, and reading it as one is what left the
  E-V8 family open for two days: in an unbucketed `capture mode "normal"` vector the single
  `Undefined` row at `t = 0` is the vector's *opening* row, written for every statistic attached to
  an object whether anything ever writes it or not. Section 21 is the measurement and the rule.
* the declared `Number of values` counts **all three** kinds of row together. The measured example:
  41 defined buckets + 59 undefined + 1 terminator = 101, which is what the parser's declared-count
  check now verifies.
* the converter's own summary columns ignore the undefined buckets. Cross-check on that example:
  the mean of the 41 defined values is `0.45951314253055198`, which is the Sample Mean of the same
  statistic in the summary export to all 17 printed digits. That also means `# elements` on a
  bucketed row is the **grid size**, not the number of samples.

### The first reference numbers we hold
From the header export of that run (one row, abbreviated):

    Ethcoax.Delay (sec)   # elements 1674   Min Time 105.479653860246   Max Time 288.600057677434
                          Sample Mean 0.002580822527   Variance 0.000005171458
                          Standard Deviation 0.002274083911
                          Min Val 0.000057636802   Max Val 0.009331457613

and the matching data export carries all 1674 (time, value) pairs. This is the shape every
`opnet.ref` will be built from: `netlab-validate parse-export` turns staging files like these
into reference numbers, and the window convention of section 5 (half-open at the top on our side,
closed on theirs) applies to the Min/Max Time columns above.

### Two things that are names and not paths

`-ov_file` is a result-set **name**, resolved against the model directory (`mod_dirs`), not a path.
Given a path the run completes normally - banner, event count, "Simulation Completed" - and writes
no container anywhere, and the conversion then fails with `Unable to find .ov file "<path>"` after
the simulation has been paid for. The converter's `-output_file_path`, by contrast, does take a
real path, and a UNC path into the shared folder works there. So a capture runs both tools with the
current directory set to the model directory and a plain base name, and only the text comes out
through the share. Each seed then deletes its own container, log and tables: the model directory is
the only directory the simulator looks in, and a seed list would otherwise fill it with one result
set per seed.

`-probe` is a result-set **name** too, and this is the correction of 2026-12-10 that matters
most on this branch. The 2026-12-09 entry above said `-probe` aborted the run with "Invalid Memory
Access"; it does not. Re-running the exact reproduction that was written down
(`-duration 300 -seed 1001 -probe "<op_models>\LANs-coaxial_ethernet.pb.m"`, nothing else changed)
prints

    <<< Recoverable Error >>> Unable to read result collection file (<the path>)
    T (0), EV (-), MOD (NONE), PROC (sim_load_models)

and then completes normally - 319,787 events, "Simulation Completed", 0.08 s - having recorded
nothing. The same run with `-probe LANs-coaxial_ethernet` works. So the failure mode of a path is
silence after a paid-for simulation, exactly like `-ov_file`, and `fetch_reference.sh` refuses a
`-probe` argument that carries a directory separator, a drive letter or the `.pb.m` extension
before anything is run. The "Invalid Memory Access" abort is real but belongs to the converter
asked for every vector (item 3 above), which does reproduce.

### What each recording route actually gives you

| route | rows | names |
|---|---|---|
| `-record_gstats TRUE` | 37 | `<group>.<statistic>` only: `Ethcoax.Delay (sec)`, `TCP.Segment Delay (sec)`, `Ftp.Upload Response Time (sec)`, `IP.Number of Hops`, ... - no node path anywhere, not one per-module name |
| `-probe <name>` | 315 | the above plus **local** ones: `<network>.<node>.<group>.<statistic>`, e.g. `<network>.<node>.Ethcoax.Deference Time (sec)` (mean 0.45951314253055198), `<network>.<node>.Ethcoax.Collision Count`, `<network>.<node>.Ethcoax.Transmission Attempts`, and link statistics `<network>.<link>.bus.utilization` (mean 0.38155741993813314) and `<network>.<link>.bus.throughput (bits/sec)` (38050.933333333327) |

So a local statistic **does** have a capture route. Two refinements of this paragraph came later
the same day (section 13), both from running a scenario of our own rather than a shipped one:

* the name composition above is what a probe file that names **no module** produces. Ours names
  one, and then the name is `<subnet>.<node>.<module>.<group>.<statistic>` with the annotation
  `<module> of <subnet>.<node>`.
* "what is not measured is whether a probe can be configured to record every sample instead of a
  bucket grid" - it can. `capture mode` is an attribute of each probe and `"normal"` records every
  sample; the grid came from the shipped probe file's own `bucket/default total/time average`. So a
  local statistic reduces with exactly the same arithmetic as our own sample series, and the three
  local statistics of `eth-coax-bus-csmacd` are captured that way.

Reading the installed coax MAC shows it registers twelve statistics `OPC_STAT_LOCAL` and exactly
one of them, `Ethcoax.Delay (sec)`, a second time `OPC_STAT_GLOBAL`. Our module makes the same
split, which is a fidelity check that passed. The 2026-12-09 conclusion drawn from it - "one
capturable number per coax scenario" - is **withdrawn**: the probe route reaches the other eleven.
`StatTarget::opnet_unreachable` stays in the case API for a statistic the reference simulator does
not register at all, but no shipped case needs it any more, and the three coax-MAC statistics that
carried it now carry the pattern they will be captured with.

### Ten seeds, end to end

Ten runs of the same scenario (seeds 1001-1010, 300 simulated seconds, `-record_gstats TRUE`) were
captured through `fetch_reference.sh`, parsed by `netlab-validate parse-export` and folded into a
reference file. This is the first time anything in this project has done that. The staging files
and the reference file are kept outside the repository, in
`~/netlab-oracles/opnet/coax-lan-10seeds/`; the numbers below are the result, reduced over the
window [110, 300) s with our own reductions:

Both sample columns are given, because they are different numbers and mixing them made this table
unreproducible once: the delay and the frame rate are the window's, while the whole-run count is
what the export's own `Number of values` says. `frames/s` is the in-window count divided by the
190 s window, so only the middle column divides out.

| seed | samples in [110, 300) | samples (whole run) | mean delay (s) | frames/s |
|---|---|---|---|---|
| 1001 | 1338 | 1674 | 0.0028971072930968 | 7.04 |
| 1002 | 1497 | 1865 | 0.0027739044095896 | 7.88 |
| 1003 | 1210 | 1547 | 0.0027144516752796 | 6.37 |
| 1004 | 2004 | 2336 | 0.0040673168481841 | 10.55 |
| 1005 | 2097 | 2466 | 0.0054895058999481 | 11.04 |
| 1006 | 2550 | 2923 | 0.0061648000850910 | 13.42 |
| 1007 | 3090 | 3429 | 0.0062441640224361 | 16.26 |
| 1008 | 3706 | 4041 | 0.0064205799027422 | 19.51 |
| 1009 | 1011 | 1350 | 0.0027126703546314 | 5.32 |
| 1010 | 1159 | 1496 | 0.0027956588715165 | 6.10 |

Mean over the ten runs: **4.228 ms**, standard deviation 1.659 ms (39.2 % of the mean), standard
error 0.525 ms, 95 % confidence interval ±1.19 ms. The per-seed values span 2.713 ms to 6.421 ms, a
factor of 2.37; the offered frame rate spans a factor of 3.67.

Those two factors are the empirical answer to the question section 1 of this document is built
around. A single replication of this scenario could have reported a mean MAC delay of 2.7 ms or of
6.4 ms with equal honesty, and nothing in a single run would have said which. Any comparison that
had been declared "1:1 agreement" or "15 % disagreement" from one run of each side would have been
measuring the seed. The harness refuses a single replication by design, and that refusal has now
been justified with the reference simulator's own numbers rather than with an argument.

### Are consecutive seeds independent replications? (measured 2026-12-10)

The confidence interval above assumes independent replications, and the ten seeds are consecutive.
In the table the per-seed means rise monotonically across six consecutive seeds, 1003 to 1008
(2.71, 4.07, 5.49, 6.16, 6.24, 6.42 ms), with the offered frame rate rising with them. Under an iid
assumption a monotone run that long in ten values has probability of order 1 %, so it is worth one
cheap check rather than an argument - and ten more runs of this scenario cost under two minutes.

Ten **widely separated** seeds (1, 9001, 17001, ..., 73001), same scenario, same 300 s, same
window, captured through the same script (`~/netlab-oracles/opnet/coax-lan-spread-seeds/`):

| seed | samples in window | mean delay (s) | frames/s |
|---|---|---|---|
| 1 | 1409 | 0.0027921716 | 7.42 |
| 9001 | 1354 | 0.0028491716 | 7.13 |
| 17001 | 1042 | 0.0027352044 | 5.48 |
| 25001 | 1426 | 0.0028522987 | 7.51 |
| 33001 | 1323 | 0.0027165125 | 6.96 |
| 41001 | 1284 | 0.0028309165 | 6.76 |
| 49001 | 1011 | 0.0025519061 | 5.32 |
| 57001 | 3386 | 0.0068777152 | 17.82 |
| 65001 | 2902 | 0.0064550922 | 15.27 |
| 73001 | 2361 | 0.0053744369 | 12.43 |

| | consecutive 1001-1010 | separated 1-73001 |
|---|---|---|
| mean | 4.228 ms | 3.804 ms |
| sd | 1.659 ms (39.2 %) | 1.720 ms (45.2 %) |
| standard error | 0.525 ms | 0.544 ms |
| 95 % CI (t, 9 df) | ±1.19 ms | ±1.23 ms |
| longest monotone run | **6** | **2** |
| lag-1 serial correlation, seed order | +0.557 | +0.555 |
| mean delay vs offered frame rate | r = +0.934 | r = +0.986 |

Conclusion: **no seed-stream dependence is detectable in the output, and the harness keeps
`seed_range()`.** CORRECTED 2026-12-10 - this check settled on "widely separated seeds", and that
is the choice that creates a lattice in the reference's *first draws*: see section 12.1, which
measures it and replaces the recommendation. The
monotone run of six does not recur with separated seeds (longest run 2), so it was a coincidence of
ordering. The lag-1 correlation is *the same* in a set whose consecutive seeds are 8000 apart as in
the consecutive set, which is the decisive point: at n = 10 that estimator is dominated by the
shape of the distribution (a few seeds give two to three times the load of the rest) and cannot
distinguish an ordering effect at all.

What the two sets agree on is the thing that matters for every future comparison: this scenario's
answer is almost entirely set by the offered load its random traffic mix happens to produce
(r = +0.93 and +0.99), that load varies by a factor of 3.3 to 3.7 between seeds, and the mean of
ten runs therefore carries a ±28-32 % interval. That is a property of the scenario, not of the seed
stream, and it is the reason a comparison needs 20-30 replications on both sides.

### Correction (2026-12-10, from the `ospf-convergence` capture): the conclusion above does NOT generalise

The conclusion "no seed-stream dependence is detectable" was measured on **this** scenario, and
this scenario has no random process start: every station's traffic source begins at t = 0, and the
quantity examined is a reduction over thousands of arrivals. It does not transfer to a scenario
whose answer depends on **one early draw**, and the `ospf-convergence` capture is one of those.
There, r1's first write instant *is* its `uniform (5, 10)` s process-start draw, so the staged
series show the reference's first random number directly, and over the nine seeds 9001…73001 it is
**affine in the seed**:

    draw (s) = 5.8548 + 3.6034e-05 x seed        R^2 = 0.99952, |residual| <= 30 ms

That is 3.6e-05 s of start phase per unit of seed, so one full sweep of the 5 s support takes about
**138,800** seed units; the standard list spaced 8000 apart covers 2.796 s of it (56 %), rises
monotonically in 9 of its 10 entries (probability 1/9! under independence), and has a spread of
0.907 s against the distribution's own 1.443 s. (Seed 1 sits off that line, so the relation is
affine over the measured range and not globally.) Our own engine's draws for the same seed list
behave like replications: longest increasing run 4 of 10, correlation with the seed -0.139.

Consequences for every future case:

* **A `seed_range()`-style arithmetic progression is a lattice sweep of any such early draw, not a
  sample of it.** Widening the spacing sweeps more of the support; it does not make the draws
  independent. A case that turns on an early draw wants a seed list fixed in advance by a rule
  that is not an arithmetic progression - and fixed *before* the capture, because re-picking seeds
  after seeing results is exactly what section 2's method forbids.
* **Welch and TOST p-values computed on such a set are nominal.** The direction is known: the
  sweep deflates the sample spread, hence the standard error, hence makes TOST too eager. Quote
  the band, the per-sample comparison and a sensitivity check instead; `ospf-convergence`'s notes
  carry a worked example.
* **It cannot touch a deterministic quantity.** Where both sides give the same number in every
  run, the seed list's structure is irrelevant - which is why that case's convergence durations and
  its eighteen per-prefix costs are unaffected.

**The harness checks this now, as a reference is being derived.** `build_reference` collects the
**first write instant** of every exported series, per run, in the order the staging files were
given - which is the order the case lists its seeds - and runs `seed_order_check` over it. For a
statistic whose source starts at a random time, that instant *is* the draw, so this is where the
dependence is visible; the reduced numbers never show it. When the sequence follows the seed list
the reference file gets a `seed-order-warning` line in its own provenance and `parse-export` prints
it to stderr. It is never an error: the numbers are the numbers, it is the confidence statement
over them that has to change.

Two criteria, because one is not enough (`sim/modules/validate/src/opnet_export.cpp`,
`kSeedOrderRho` / `kSeedOrderRunP`): Spearman's rank correlation with the position in the seed
list at or above 0.9, **or** a monotone run whose probability under independence,
`2 (n - L + 1) / L!`, is at or below 1e-3. The `ospf-convergence` capture is why: one seed of its
ten sits off the affine line, which leaves a monotone run of 9 (p ≤ 1.1e-5) but drags Spearman
down to +0.455. The check says nothing when it cannot - fewer than four runs, or fewer than half
the instants distinct, which is what a source that starts at t = 0 in every run looks like, and
which is why the coax capture is silent under it.

### What this capture is *not*

It is not a comparison. This scenario cannot be reproduced with today's modules - its traffic is
the standard application/profile framework plus H.323 call signalling - so there is no number of
ours to put beside those ten. It is kept as an oracle of the reference simulator's behaviour and as
the end-to-end proof that the capture path works; it is deliberately **not** checked in under
`sim/validation/reference/`, where it would look like a case's reference. The scenario that *can*
be compared is described in `eth-coax-bus-csmacd`'s `opnet_note`; it was written as an EMA program
later the same day and captured, which is section 13.

### The parsers, afterwards

Both body parsers were wrong on the first line of the body and are now label-driven: the labels the
converter prints are tabulated per format letter, so a body that does not match its declared
`#@format` is a parse error with a line number instead of numbers read out of the wrong column.
Cross-checks that now hold on real data:

* the series export of a statistic and the summary export of the same run agree exactly: 1674
  samples over [105.479653860246, 288.600057677434] s from both the short (`HOS#`) and the default
  (`HOSRFdha#`) preamble form, and the mean we compute from the series equals the converter's own
  `Sample Mean` column to all twelve printed digits it carried (0.002580822527), as do its Min Val
  and Max Val. (That comparison is 12 digits because the 2026-12-09 summary export was converted
  without the precision options; at 17 both forms print 17 significant digits.)
* every measured shape of a summary row for a statistic that was registered but never written is
  refused by name instead of becoming a reference value of 0 - including the single-object shapes,
  which the first version let through: `# elements` 1 with empty columns reported the misleading
  "the export has no sample-mean column", and `# elements` 1 with literal zeros became a confident
  0. A single object is the common case (one server, one router), not an edge case.
* a probe-collected (bucketed) series parses: `Undefined` buckets are counted and never reduced as
  zeros, the `Vector end` terminator ends the series and is a named parse error anywhere else, and
  the declared element count is checked against samples + undefined + terminator.
* five excerpts of the real exports are checked in as parser fixtures
  (`tests/data/export_real_*.txt`, `export_bad_vector_end_midway.txt`): numbers only, with their
  provenance inside each file. The bucketed one carries our own network and node names - the
  layout and the numbers are measured, the example project's object names are its model content
  and are not reproduced.

### 12.1 "Widely separated seeds" is a LATTICE, not a sample (2026-12-10, correction)

The check above looked for a seed-stream effect in the *output* of ten runs, found none, and
settled on **widely separated seeds** - in practice an arithmetic progression with step 8000. That
recommendation is wrong at the only place it matters, and this subsection is the correction. The
statement it replaces is "no seed-stream dependence is detectable": that remains true of what it
measured (the per-run mean delay, at n = 10, where the lag-1 estimator is dominated by the shape
of the distribution). It is not true of the *draws*.

**Measured, from the first capture's 20 staging exports of `rip-convergence`** - which live
outside the repo, in `~/netlab-oracles/opnet/ema/refroot/rip-convergence/staging/`, since only
numbers come in here. That case's reference
side draws each router's RIP start time once, from uniform(5, 10) s, as the first draw of the run;
it is observable as the instant that router's `RIP.Traffic Sent (packets/sec)` series first goes
non-zero. Normalising to `u = (t - 5)/5` and taking the successive differences in seed order, over
seeds 1, 9001, 17001, ..., 153001:

| router | successive difference in `u`, seeds 9001..153001 | distinct values |
|---|---|---|
| `r0` | +0.6054, eighteen times | 1 |
| `r1` | +0.9695, eighteen times | 1 |
| `r3` | +0.2134, eighteen times | 1 |

Eighteen consecutive increments that agree to four decimals is not a sample from a continuous
distribution. The reference's seeding is **affine in the seed** over this range, so an arithmetic
seed list produces an arithmetic progression of first draws modulo the support: a rank-1 lattice.
(Seed 1 is off the line - its increment to 9001 is +0.7156 where every later one is +0.9695 - so
the map is affine over the separated range but not through the small seeds.)

What that costs is not academic. `r1`'s step is -0.0305 per 8000 seeds, so its twenty draws walk
monotonically 7.0947 -> 5.1099 s, wrap, and walk 9.9572 -> 9.3465 s: the interval (7.10, 9.35) s
of its own uniform(5, 10) support is **never sampled**, the sample covers 61 % of the support, and
the twenty-run sample mean start time is 7.11 s against the model's 7.50 s. A 0.39 s bias in one
router's start time is the same order as the differences of means the case reports (0.12 - 0.63 s).
A lattice sample also has nothing like `n - 1` degrees of freedom: its mean is a stratified
estimate when it covers the support and a biased one when it does not, and the Welch/TOST pair of
section 2 - which assumes independent replications on both sides - is not computing what its
`p` says it is.

**Two rules follow, and they are now checked rather than recommended.**

1. A case that has a reference scenario must not use a seed list in arithmetic progression.
   `ValidationCase::validate()` refuses one unless the case fills in `seeds_arithmetic_ok` with
   the reason it is harmless there, which is honest only when every compared statistic of that
   case is deterministic on both sides. `eth-coax-bus-csmacd` fills it in for exactly that reason;
   `rip-convergence` does not and must not.
2. `build_reference` warns when a captured sample's successive values in seed order have a
   constant difference (the same signature at one remove), so a lattice that reaches the
   *statistic* is visible in the capture rather than in a review six weeks later.

#### The replacement seed list for `rip-convergence`: declared here BEFORE it was measured

This subsection is committed before the first new reference run of the re-capture, so that the
order of events is in the history and not in anybody's word (the problem finding 5 of the review
raises about the equivalence band). What follows is fixed from this commit on.

* **The equivalence band does not move.** It stays 2.5 s absolute for the five convergence times,
  whatever the re-capture turns out to say. A band is never widened to make a case pass; if the
  new reference spread makes 2.5 s inconclusive by construction, that is reported as the result.
* **The only diagnostic the seed choice may look at is the first draw** - the start-time instants
  above - measured by `~/netlab-oracles/opnet/ema/src/nlrip_startdraw_probe.sh` in a **12 s** run
  per seed. Twelve seconds is after the start times (support ends at 10 s) and 48 s before the
  break; no compared statistic of the case exists in such a run. No convergence time, no routing
  table and no traffic figure is looked at before the list is fixed.
* **Candidate lists, in this order.** The first one that passes the criterion below is the case's
  new seed list. Every candidate measured is written up here with its numbers, whether it passed
  or failed.
  1. `C1`, "nothing up my sleeve": the first twenty four-digit blocks of the decimal expansion of
     pi after the point - 1415 9265 3589 7932 3846 2643 3832 7950 2884 1971 6939 9375 1058 2097
     4944 5923 783 1640 6286 2089. Not an arithmetic progression at any lag, fixed by a definition
     outside this project, and reproducible by anyone.
  2. `C2`: the first twenty primes - 2 3 5 7 11 13 17 19 23 29 31 37 41 43 47 53 59 61 67 71.
  3. `C3`: twenty consecutive seeds, 1..20.
* **The criterion**, applied to all five routers' draws `u = (t - 5)/5` in seed-list order:
  * **L1, no lattice**: no run of five or more consecutive successive differences
    (`u[i+1] - u[i]` mod 1) that agree within 1e-3. The present list fails this with a run of 18.
  * **L2, coverage**: every gap between adjacent order statistics of the twenty `u` values,
    counting the wrap-around gap, is at most 0.30 of the support. An iid sample of 20 passes this
    about 98 % of the time (`P(max gap > x) ~ n(1-x)^(n-1)`); the present list fails it at `r1`
    with a gap of 0.45.
  * Nothing else. In particular the sample mean of the draws is *reported* but is not a criterion,
    because a criterion on the mean of the draws would be a criterion on a strong predictor of the
    compared statistic.
* If all three candidates fail, the list is **not** chosen by searching further: that outcome
  would mean the reference's seeding cannot produce twenty draws that behave like a sample, which
  is a result about the reference simulator and would be written up as one, with the case's
  distributional comparison narrowed to say so.

#### The measurement: `C1` passes, and is the list

Measured immediately after the commit above, 20 runs of 12 s, five draws each
(`startdraw-C1-pi.txt` beside the probe script). `C2` and `C3` were never run, because the rule
says the first list that passes is the list:

| router | L1 longest run of equal successive differences (needs < 5) | L2 largest gap (needs <= 0.30) | mean of `u` | sd of `u` |
|---|---|---|---|---|
| `r0` | 1 | 0.275 | 0.431 | 0.238 |
| `r1` | 1 | 0.213 | 0.605 | 0.297 |
| `r2` | 1 | 0.118 | 0.553 | 0.296 |
| `r3` | 1 | 0.124 | 0.524 | 0.322 |
| `r4` | 1 | 0.128 | 0.537 | 0.302 |

No two successive differences agree even once anywhere in the five sequences (the old list had
runs of eighteen), the worst gap is 0.275 of the support against the old list's 0.45, and all five
sample standard deviations sit within 12 % of `1/sqrt(12) = 0.2887`, the value a uniform sample
has. `r1`'s mean is the furthest off 0.5, by 1.63 standard errors. The five routers' draws are now
the case's twenty reference seeds:

    1415 9265 3589 7932 3846 2643 3832 7950 2884 1971 6939 9375 1058 2097 4944 5923 783 1640 6286 2089

Everything the case reports from this point on - the reference capture, our own 20 runs, and both
sides of the five convergence-time comparisons - is over that list.

**A transcription slip in it, disclosed.** Blocks 17 to 20 of pi are 0781, 6406, 2862, 0899, and
the list first committed above carried 783, 1640, 6286, 2089 in those four places - written out by
hand and wrong. Both lists were captured in full (three snapshots, 60 runs each) and the case uses
the CORRECT one, because that is what the declared rule says; the slip list's own numbers are kept
in this document's section 12.2 so that the choice can be audited rather than taken on trust. The
sixteen blocks they share are right in both. Nothing was re-chosen: the corrected seeds are what
pi's digits say, not what any result preferred - and, as section 12.2 records, the corrected list
is the one with the *weaker* verdict of the two.

**The rule has a second application, and it was applied before the capture rather than after.**
`mm1-queue` (section 18) is a queue driven entirely by random interarrivals, so a lattice in the
reference's first draw is exactly the wrong failure for it. Its case notes declare the same three
candidates and the same two criteria - rescaled for sixty seeds: L2 at 0.15 instead of 0.30,
because the expected largest gap of a sample shrinks with n - and the diagnostic (sixty 3 s runs,
the first value of the source's packet-size series) was run before any reference number existed.
`C1` there is the first sixty four-digit blocks of **e**, and it passed: longest run of equal
successive differences 1, largest gap 0.1158. Two differences from this case worth copying: the
list is **computed rather than transcribed** - which is the direct answer to the slip disclosed
above, and it is re-verified against a from-scratch summation of 1/k! in the case notes - and the
diagnostic reads the first draw from a SERIES export, because the summary export's first-value
column was measured to read `Undefined` for a probe-collected vector.

### 12.2 Twenty runs a side do not decide this statistic (measured 2026-12-10)

The re-capture produced a result that no amount of rewording can soften: **the verdict of the five
convergence-time comparisons depends on which twenty seeds the reference side is captured over.**
Three captures of the same scenario, 20 runs each, read identically:

| statistic | arithmetic list (a lattice) | pi list, slip in 4 of 20 | pi list, corrected | ours, 200 runs |
|---|---|---|---|---|
| `r0` mean | 13.088 | 12.329 | 12.587 | 12.373 (se 0.178) |
| `r1` mean | 10.270 | 9.840 | 9.955 | 9.751 (se 0.128) |
| `r2` mean | 8.288 | 8.776 | 8.762 | 8.211 (se 0.088) |
| `r3` mean | 9.641 | 10.345 | 10.719 | 9.615 (se 0.147) |
| `r4` mean | 11.955 | 12.941 | 13.615 | 12.174 (se 0.197) |
| `r4` sd | 2.870 | 2.638 | 2.657 | 2.789 (CI 2.53-3.08) |
| verdict of the five | 5 pass | 5 pass | **4 pass, 1 inconclusive** | - |

The three reference estimates of `r4` straddle ours (11.96, 12.94, 13.62 against 12.17) and their
spread is what 20 runs of a quantity with sd 2.7 does: the standard error of each is 0.59 s.
Nothing is wrong with any of the captures. What is wrong is the claim that twenty runs a side
settle this comparison, and the arithmetic that says so was always available:

| router | sd (ref / ours) | standard error of the difference, n = 20 a side | the TOST decides only if the observed difference is below |
|---|---|---|---|
| `r0` | 2.94 / 2.52 | 0.865 | 1.04 s |
| `r1` | 2.08 / 1.81 | 0.618 | 1.46 s |
| `r2` | 1.02 / 1.24 | 0.359 | 1.89 s |
| `r3` | 1.87 / 2.08 | 0.627 | 1.44 s |
| `r4` | 2.66 / 2.79 | 0.861 | 1.05 s |

(`2.5 - t(0.95, 38) * se`: a 2.5 s band cannot conclude equivalence once the point estimate eats
more than that.) The observed difference at `r4` is 1.70 s, so it lands outside the decidable
range and the comparison is `inconclusive` - which is the harness reporting its own resolution
honestly, not a disagreement between the two simulators.

**The fix is replications, and it is declared here before it is run.** The band stays 2.5 s. The
case's reference sample is extended to **sixty** runs a side, by the same rule and in the same
order: pi's first sixty four-digit blocks, of which the twenty already captured are the first
twenty, computed this time rather than transcribed (blocks 21-60 are 8628 348 2534 2117 679 8214
8086 5132 8230 6647 938 4460 9550 5822 3172 5359 4081 2848 1117 4502 8410 2701 9385 2110 5559
6446 2294 8954 9303 8196 4428 8109 7566 5933 4461 2847 5648 2337 8678 3165). Sixty runs a side
halve the standard error of the difference and move the decidable range at `r4` from 1.05 s to
1.68 s. No seed is dropped, none is chosen, and the extension is by a published rule rather than
by taste - which is the only form of "more seeds" that is not the same thing as capturing until
the answer is liked. If the 60-run comparison is inconclusive or fails, that is the result and it
stays in the report.

#### The 60-run result

Captured 2026-12-10: 40 more seeds x three snapshots = 120 more reference runs, 180 in all, and
our own 60 over the same list. `netlab-validate run rip-convergence`: **72 pass, 0 fail, 0
inconclusive.**

| router | reference mean (n=60) | our mean (n=60) | difference | ref sd | our sd | difference-test p | equivalence p |
|---|---|---|---|---|---|---|---|
| `r0` | 12.303 | 12.000 | -0.302 | 2.683 | 2.650 | 0.536 | 7.6e-06 |
| `r1` | 9.754 | 9.550 | -0.204 | 1.876 | 1.961 | 0.561 | 7.8e-10 |
| `r2` | 8.559 | 8.012 | -0.547 | 1.034 | 1.277 | 0.011 | 1.0e-15 |
| `r3` | 10.164 | 9.588 | -0.576 | 1.784 | 1.964 | 0.095 | 6.7e-08 |
| `r4` | 12.680 | 12.205 | -0.475 | 2.517 | 2.838 | 0.334 | 3.4e-05 |

What the extra replications bought, in the two places it matters:

* **`r4` is decided.** Its point estimate was 1.70 s at twenty runs and is 0.475 s at sixty -
  which is what the 200-run estimate of our own side had already said the gap was. The 20-run
  reading was three quarters noise.
* **Issue R-V1 does not survive.** Our standard deviation is now the LARGER one at four of the
  five routers (ratios ours/theirs 0.99, 1.05, 1.24, 1.10, 1.13) where the lattice capture had it
  smaller at all five (0.60, 0.85, 0.65, 0.75, 0.93). The only ratio near significance is `r2`'s
  variance ratio of 1.52 (F(59,59), p about 0.06), and it points the other way. "Our convergence
  distribution is narrower than theirs" was an artefact of the reference sample being a lattice.

What it did NOT buy, and this is the honest residue: all five differences of means have the same
sign - our tables settle 0.20 to 0.58 s earlier than theirs at every router - and at `r2` that
difference is resolvable (difference-test p = 0.011). The five are not independent (one run's five
numbers share the same five start draws), so five-of-five is not 1/32. It is inside the
equivalence band everywhere, and `sim/docs/rip.md` R-V1 records it with its numbers as the open
part.

#### `r2`'s convergence time has a closed form after all, and both sides match it

Found while chasing that residue, and it turns one of the five statistical comparisons into an
anchored one. `r2` is one hop from both of its neighbours, and the first update either neighbour
sends carries that neighbour's connected prefix, so `r2`'s "latest install time over its RIP
routes" is just `max(start[r1], start[r3])` - *if* a route is installed the instant the update
carrying it arrives. On the reference side that last condition is MEASURED, not assumed: over the
twenty seeds whose start draws were also measured, `r2`'s install time minus the neighbour's own
first-send instant is

    n = 40 one-hop observations, mean +0.00012 s, sd 0.00036 s, largest |lag| 0.00054 s

i.e. zero to the last digit the `InsertTime` column prints (three decimals). The same check against
`max(start[r1], start[r3])` per seed agrees to 0.00054 s on every one of the twenty. So the
distribution is the maximum of two independent uniform(5, 10) draws: **mean 25/3 = 8.3333 s, sd
5/sqrt(18) = 1.1785 s**, now carried in `analytic.ref` and recomputed by `test_cases.cpp`.

| | mean | sd |
|---|---|---|
| closed form | 8.3333 | 1.1785 |
| reference, n = 60 | 8.559 (+1.69 se) | 1.034 (-1.3 se) |
| ours, n = 60 | 8.012 (-1.95 se) | 1.277 (+0.9 se) |
| ours, n = 1000 | see `sim/docs/rip.md` R-V1 | |

Both sides straddle the same third number, which is a better statement than either side's
agreement with the other.

---

## 13. Building the comparable scenario BY PROGRAM: the EMA recipe (2026-12-10)

Section 12 ended with one blocker: no shipped scenario can be reproduced with our modules, and no
scenario of ours existed on the reference side, so the first real comparison waited on a GUI
session. It does not any more. The installation ships **`op_mkema`**, the compiler of its External
Model Access (EMA) API, and a C compiler is now installed, so a scenario can be *written as a
program*. Everything below is our own description of what we did; the programs themselves live
outside this repository, with the reference tooling, in `~/netlab-oracles/opnet/ema/`.

### Why a program and not the GUI

A model file is binary (34 % printable), so hand-authoring one is not an option. The GUI is the
other option and it is the wrong one for this project: a scenario clicked together once cannot be
reviewed, cannot be diffed, cannot be rebuilt from a description and cannot be parameterised. An
EMA program can. The scenario this section builds is about 430 lines of C (plus 150 for the repair
program and 50 for the code-generation tool) and takes its station count, bus geometry,
interarrival, packet size and start time on the command line.

### The minimum recipe

The programs are outside this repository, with the reference tooling, in
`~/netlab-oracles/opnet/ema/`; the `README.md` there carries the **call-level** recipe - which
function sets what, with which constants and type codes, and the verbatim text of the two
diagnostics below - because that is the reference simulator's own API surface and
`sim/CONTRACT.md` keeps it out of the product. What belongs here is what we measured: the steps,
the traps and the numbers.

**1. One source file per program, with the suffix the EMA compiler recognises** (`.em.c` /
`.em.cpp`), holding an ordinary `main`. Error handling is two globals the API sets after every
call - a status and a message - and checking them after each call is all of it.

**2. Initialise the API first, with an EMPTY preference list.** Two traps, both paid for:

* the arguments the initialisation call takes are the *simulator's preferences*, not the
  program's. Handing it our own `argv` makes it reject the first argument that is not a `-flag`
  and abort. A program that wants its own command line initialises with zero preference arguments
  and parses `argv` itself.
* the API's own null-pointer constant is not declared by its EMA header alone, so a plain null
  pointer is what we pass.

Of the initialisation modes, the one to use prints why a call failed and returns, instead of
ending the program on the first failure.

**3. Create a model of the network domain, then one object per thing in it.** The object types
this scenario needs are: a fixed subnet and its view object, fixed nodes, a bus link, a tap per
node, and plain points for the bus link's path.

**4. Set attributes as (name, component, value) trios**, terminated by an end-of-list marker. The
*component* says which part of the attribute is being written: the value itself, one element of an
array attribute, the declared type of a polymorphic attribute, or the enabled/disabled toggle. A
list-valued attribute takes a list object - and an **empty** list is still required, which is the
fourth trap: a network model whose model-level attributes are unset is refused at write time, with
a message naming the first one missing (for us, the attribute that names the view subnet). Setting
the handful of model-level attributes - the file set, the keyword list, the view subnet and the
view index list - is the minimum.

**5. Write the model under a BASE NAME**, not a path: the write call appends the model directory
and the type suffix itself, exactly like `-ov_file`. It reports failure and says why.

**6. Compile and run, inside the VM:**

    op_mkema -m <base>                 ->  <base>.dev32.i0.em.x   (in the model directory)
    <base>.dev32.i0.em.x <args>        ->  <base>.nt.m

Both the source and the executable live in the model directory (`C:\Users\Docker\op_models`, the
only `mod_dirs` entry), which is also where the model file lands - so a scenario is runnable the
moment the program has run. `op_mkema -num_err <n>` prints the compiler's own errors.

### The learning tool: let the simulator write the EMA code

The most useful thing the API does is read an existing model and write out a program that
recreates it, object by object and attribute by attribute. A 20-line wrapper around that one call
(`nlgen.em.c`) answers "which call sets this attribute, with which value type" by *measurement*,
for the network domain, a node model, a process model and a probe list alike - without guessing
from the manual. Every attribute name, type code and value form in the recipe below was read out
of such generated code, not inferred.

It is also how the three facts below were established, each of which would have cost an afternoon
of guessing:

| what | value |
|---|---|
| the coax bus link model | `eth_coax`, `data rate` 10 000 000, `packet formats` "ethernet", `delay` in **s/m** (the shipped scenario uses 5.1282e-9 s/m = 0.65 c) |
| the tap | model `eth_tap`, with `transmitter` / `receiver` set to the *hierarchical* module names `<node>.<module>`, `site` = the node object, `bus` = the bus-link object |
| a station's promoted attributes | `Lowest`/`Highest Destination Address` (integer) and the compound `Traffic Generation Parameters` |

### Setting a node's promoted attributes, including a compound one

A fixed node object has only built-in attributes (`name`, `model`, `x position`, `subnet`, ...).
Everything a node model *promotes* has to be **declared on the object first** - with a properties
record giving the attribute's units, default value, comments, flags and data type - and only then
can a value be set on it. The declared name and type must match what the node model promotes
exactly: the simulator silently discards a value for a promoted attribute it cannot match, which
is a trap worth naming because the scenario then runs and produces plausible, wrong numbers.

A **compound** attribute's value is a table: a row count plus an array of row objects, each row's
fields declared and set the same way as a node's. Compounds nest:
the traffic generator's parameters are one row with `Start Time`, `ON State Time`,
`OFF State Time` and `Packet Generation Arguments`, and that last field is itself a compound value
with one row carrying `Interarrival Time` and `Packet Size`. All four leaves are **distribution
specification strings** - `"constant (0.01)"`, `"exponential (1.0)"` - so a *constant* process is
set, not hoped for.

**MEASURED, and it decides whether the comparison means anything: `Packet Size` is in BYTES.** The
station model's own documentation calls it a packet length in bits. A `Packet Size` of
`constant (1000)` produces a frame of 8208 bits on the wire (820.8 us at 10 Mbit/s), i.e. a payload
of 8000 bits; `constant (125)` produces the 1208-bit frame this case is about. The first run is
what said so, and it said so in the delay statistic to 17 digits.

So the generator program takes the payload in **bits** on its command line - the case's own
`payload_bits`, passed verbatim on both sides - and does the division itself, refusing a payload
that is not a whole number of bytes instead of rounding it. Checked on 2026-12-10 by rebuilding
the program in the VM and regenerating the scenario from `... 0.01 1000 0.1`: the network model it
writes is identical to the captured one byte for byte apart from the creation timestamps embedded
in it (22 bytes in 11 places), and the generator attribute in it still reads `constant (125)`.
Before that the argument was labelled "packet bits" and read as bytes, which is the one mistake
that silently produces the 6.8x larger frame.

### The probe list, and the end of the bucket-grid caveat

A probe list is a model of its own domain: one model-level attribute names the network (its base
name), then one object per probe, and the whole list is written under the **same base name as the
network** so that `-probe <name>` finds it.

* a probe for a **global** statistic carries `group` and `statistic` as *separate* attributes -
  `"Ethcoax"` and `"Delay (sec)"`, not the composed `"Ethcoax.Delay (sec)"`.
* a probe for a **node** statistic carries `subnet`, `node`, `module`, `group` and `statistic`,
  each its own attribute. `"*"` is accepted as a wildcard in `subnet` and `node`.
* both also carry a vector-data toggle, a draw style, a position - and the one that matters,
  **`capture mode`**.

`capture mode` settles the caveat section 12 left open. Its values are `"normal"`,
`"sample/<n>"`, `"bucket/<n>/<mode>"` and `"glitch removal"`, and **`"normal"` records every
sample**. The 101-point bucket grid read on 2026-12-10 was not a property of the probe route: the
shipped probe file sets `bucket/default total/time average` on its probes. With `capture mode
"normal"` a probe-collected vector is the raw sample series, reducible with exactly our own
arithmetic. The three local statistics of `eth-coax-bus-csmacd` therefore need no caveat any more.

### What a probe-collected local statistic is called

MEASURED on our own scenario, correcting section 12's reading:

    <subnet>.<node>.<module>.<group>.<statistic>     seg.s1.mac.Ethcoax.Traffic Received (bits/sec)
    annotation column:  "<module> of <subnet>.<node>"

The module **is** in the name when the probe names a module. The earlier reading
(`<network>.<node>.<group>.<statistic>`) came from the shipped probe file, whose probes name no
module. A global statistic keeps its bare `<group>.<statistic>`.

**And then the TCP capture measured the opposite, with probes that also name a module** (2026-12-10).
On `NLTCP-xfer`, whose probes name `tcp` and `application`, the names have FOUR parts and no
module:

    <subnet>.<node>.<group>.<statistic>              Logical Network.client.TCP.Traffic Received (bytes)
    annotation column:  "<node> of <subnet>"

A pattern that names the module (`...client.tcp.TCP.Traffic Received (bytes)`) matched nothing -
measured side by side with one that does not, in the same batch, against the same container. So
the composition is a property of **the statistic**, not of the probe: the ethernet MAC's local
statistics carry their module, these TCP ones do not, and the only safe procedure is to export the
`-vector_header` summary of one run first and read the names out of it before writing a single
pattern. That costs one conversion and it is the cheapest step in a capture.

### `-vector_patterns` takes ONE pattern per invocation

Section 5 recorded, as a guess, that a `<string list>` preference takes one comma-separated value.
MEASURED 2026-12-10, on a container that holds all four statistics: it does not, and the failure is
silent.

| form | result |
|---|---|
| `-vector_patterns "a"` (one pattern, fully qualified or with a LEADING `...`) | works |
| `-vector_patterns "a,b"` | **empty export** - no rows, no error, exit 0 |
| `-vector_patterns "a" -vector_patterns "b"` | only `b` is exported (a second assignment of the same preference, as the help says) |
| `-vector_patterns "...Ethcoax..."` (leading **and** trailing `...`) | **empty export** |

Two more forms were measured on 2026-12-10 against the `tcp-transfer` container, and both
matter because both fail silently in the same way:

| form | result |
|---|---|
| `-vector_patterns "...<exact remainder of the name>"` | works, and it is the ONLY form that does |
| `-vector_patterns "...<prefix>*"` (a trailing `*`) | **empty export** - no rows, no error, exit 0 |

So a hierarchical name that carries an annotation suffix has to carry it *in the pattern*,
brackets and all: `...server.TCP Connection.Sent Segment Sequence Number <Conn 1 [Ftp]: (Port 20)
<-> Logical_Network_client (Port 1024)>`. `cmd.exe` does not treat `<` and `>` inside double
quotes as redirection, so such a pattern survives a batch file unharmed.

So a multi-statistic capture is one conversion per pattern of the same result container.
`fetch_reference.sh` now does that, checks each conversion on its own and names the pattern that
came back empty, and concatenates the bodies: a series export is one block per statistic (an empty
line, the preamble, the column header, the rows), so several single-statistic exports concatenate
into byte-for-byte the layout of one multi-statistic export, and the parser needs no change.

### The scenario, in our own words

`nlcoax.em.c <base> <bus delay s/m> <spacing m> <stations> <interarrival s> <payload bits> <start s>`
builds, for the arguments `NETLAB-ethcoax4 5e-9 50 4 0.01 1000 0.1`:

* a top-level global subnet `top`, and inside it a fixed subnet `seg` whose **grid unit is
  metres**. The grid unit is load-bearing: the bus propagation delay is the link's per-metre
  `delay` attribute times the distance the kernel measures *along the bus*, so the geometry has to
  be in units we chose;
* four nodes `s0..s3` of model `nl_ethcoax_station` at x = 0, 50, 100, 150 m, y = 0;
* one `eth_coax` bus link along y = 0 from x = -1 to x = 151 m, 10 Mbit/s, `delay` 5e-9 s/m, so
  two adjacent taps are **250 ns** apart - the case's `tap_delay_s`;
* one `eth_tap` per node at the node's own x, binding `s<i>.bus_tx0` and `s<i>.bus_rx0` to the bus;
* per node: `Lowest` = `Highest Destination Address` = the neighbour's index (0->1, 1->2, 2->3,
  3->2, so every frame travels exactly one tap spacing), and
  `Traffic Generation Parameters` = Start Time `constant (0.1 + 0.0025 i)`, ON State Time
  `constant (1e+06)` (longer than any run, so the source never leaves the ON state), OFF State Time
  `constant (0)`, Interarrival Time `constant (0.01)`, Packet Size `constant (125)` bytes;
* a probe list of the same base name with one global probe for `Ethcoax.Delay (sec)` and, per node,
  four node probes (`Load (bits/sec)`, `Traffic Received (bits/sec)`, `Transmission Attempts`,
  `Delay (sec)`) on module `mac`, all with `capture mode "normal"`.

The capture itself is reproducible offline, which is the point of keeping parsing separate from
fetching: `netlab-validate parse-export --case eth-coax-bus-csmacd --out <file> <the ten staging
files>` reproduces every `value` and `sample` line of the checked-in `opnet.ref` exactly (the only
difference is which seed's converter command the provenance block happens to quote). So the
reference numbers can be re-derived from the captured text without touching the VM again, and a
parser fix is re-applied to old captures for free.

That the geometry came out exactly as intended is not an assumption: the frame delay the reference
simulator reports is `1.2105e-4` s to every digit it prints, and `1.2105e-4 = (1000 + 208)/1e7 +
2.5e-7`. A tap spacing other than 250 ns, or a payload other than 1000 bits, could not produce
that number.

### One installed model had to be repaired first

The first run of the scenario aborted. Its abort message says that the FSM of one module had
more than one true transition out of a state called `DISCARD`, and names the instant
(t = 0.100821 s), the event number, the module - the `sink` of station s1 - and the kernel
procedure that caught it. (The wording here is ours; the reference's own text is quoted only in
`~/netlab-oracles/opnet/ema/README.md`, outside this repository.)

The `sink` process model of this installation is damaged. It carries two states that no sink needs
(`st_12`, `st_13`) and a second **unconditional** transition out of `DISCARD` beside the original
`DISCARD -> DISCARD` self transition, so the FSM is ambiguous on the first packet the sink
receives. Its file is the only process model in the installed library whose header names this
machine and revision 2 instead of the vendor's build host and revision 1, so it was modified in
place at some point; no shipped example scenario uses a node model that contains a `sink` module,
which is why nothing had hit it before. `nlfix.em.c` writes two repaired **copies** into the model
directory and never touches the installation: `nl_sink` (the same model with that one transition
destroyed) and `nl_ethcoax_station` (`ethcoax_station_adv` with its sink module's `process model`
attribute pointed at `nl_sink`). The sink only discards packets and registers nothing this case
compares, so the repair cannot move a compared number - but it is a change to the reference side
and it is recorded here rather than left as a footnote.

---

## 14. The IP forwarding comparison: `ip-forward-chain`, and what a capture is worth (2026-12-10)

(Several cases were captured in parallel on their own branches the same day and are all on this
branch now; what is written below is about this case and does not depend on the order in which
they landed.)

The coax case compared one MAC on one shared medium. This one compares the **IP forwarding path**:
one constant-bit-rate flow over four point-to-point hops and three statically routed routers,
`h1 - r1 - r2 - r3 - h2`. Seven statistics, ten paired seeds on each side, the probe route, window
[10.005, 100.005) s. Every parameter of the two scenarios, and every number below, is justified in
`sim/validation/cases/ip-forward-chain.md`; the scenario is built by `nlipchain.em.c` outside this
repository and captured by `nlipchain_capture.sh` beside it.

### The verdict

| statistic | reduction | reference | ours | difference | band | verdict |
|---|---|---|---|---|---|---|
| `h2.traf_gen` `IP Traffic Generator.Delay (secs)` | mean | 0.020894000000010179 s | 0.020893999999998712 s | -1.1467e-14 s, -5.5e-13 relative | 3e-14 s | pass |
| `h2.traf_gen` `...Traffic Received (packets/sec)` | sum/time | 50 | 50 | 0, bit-identical | 1e-9 | pass |
| `h2.traf_gen` `...Traffic Received (bits/sec)` | sum/time | 200000 | 200000 | 0, bit-identical | 2e-7 | pass |
| `(global)` `IP.Number of Hops` | mean | 4 | 4 | 0, bit-identical | 1e-12 | pass |
| `r2.ip` `IP.Processing Delay (sec)` | mean | 1.000000000230162e-05 s | 1.000000000000069e-05 s | -2.3009e-15 s | 3e-14 s | pass |
| `r2.ip` `IP.Traffic Received (packets/sec)` | sum/time | 50 | 50 | 0, bit-identical | 1e-9 | pass |
| `r2.ip` `IP.Traffic Sent (packets/sec)` | sum/time | 50 | 50 | 0, bit-identical | 1e-9 | pass |

Both sides are deterministic - ten runs each, zero variance, and the reference executed exactly
173,425 events for every one of its seeds - so the verdict takes the exact branch of section 2's
rule and no t-test is involved. **Five of the seven numbers are bit-identical across the two
simulators**; the two that are not are the two time quantities, and both differences are below one
`ulp` of the run length, which is the bound section 6 derived. The bands were declared before the
capture and not touched afterwards; the measured differences use 38 % and 8 % of the time band.

The closed form is the third party on the numbers: `4 * (1 ms + 4216/1e6 s) + 3 * 1e-5 s` =
20.894 ms exactly, and every row agrees with it as well as with the reference. What that is worth
needs two qualifications, which the case notes carry in full
(`sim/validation/cases/ip-forward-chain.md`, "what our side's delay is made of" and "how many
independent quantities are really compared"):

* **the seven statistics are four quantities.** The delay; the hop count; the per-hop CPU service
  (which is also the 30 us the delay contains three times); and the flow's packet rate, reported
  at three places along the chain - of which the sink's throughput in bits is row 2 times the
  constant 4000-bit payload, exactly, on both sides, so it is the arithmetic image of another row
  rather than a quantity of its own. It is kept because it is the one bits-per-second statistic
  both sides register.
* **on the delay, our side and the closed form are not independent parties.** This case has no
  transmitter module, so our runner gives every hop the stream delay
  `prop + (dgram_bits + kPppHeaderBits)/rate` taken straight from the closed form, and with
  `qos_scheme = None` nothing in our model serialises a packet at a bit rate at all. 20.864 ms of
  the compared 20.894 ms (99.86 %) is therefore a constant the case computes, and 30 us comes out
  of a model mechanism. MEASURED: with the case's interfaces set back to
  `LowerLayer::Unspecified`, so that our IP adds no PPP header anywhere, `run-stats` is
  byte-identical and the comparison still passes 7/7. So this row compares **the closed form
  against the reference simulator** on the serialisation term - which is a real result, their
  framing is measured by it - while our side contributes the hop count, the service count and the
  fact that nothing queues. Our own framing and serialisation are guarded where they are
  observable instead: `sim/modules/ip/tests/test_ppp_framing.cpp` pins the SIZE our IP puts on the
  wire on a PPP interface, add path and strip path separately.

### What the capture was actually worth: two parameters that were wrong

Both sides had been made to agree with the *same* closed form before the capture, and the case
passed. The capture still found two mismatches, because our closed form and our scenario were wrong
in the same two places - which is exactly the failure mode that a theory-only case cannot see:

1. **56 bits of PPP framing per datagram per hop.** Their hosts and routers
   (`ppp_ip_station_adv`, `slip2_gtwy_adv`) put IP on PPP point-to-point interfaces, where their IP
   layer adds a 56-bit PPP header. Our `ip` module models exactly that already
   (`ip::kPppHeaderBits`, and the `tcp-transfer` work measured the same 7 bytes independently), but
   neither the case's closed form nor its interfaces had the header: 4 * 56 bits = **224 us** of a
   20.894 ms delay, 1.1 %. The fix that moved our number was the closed form's `frame_bits`;
   declaring the interfaces `LowerLayer::Ppp` made the two scenarios the same kind of link but
   changes no compared number, for the reason stated above. Stating it the other way round, as
   this section first did, credited a comparison with something it does not cover.
2. **The forwarding-CPU service rate.** The case asserted 100000 packets/s was the installed
   router's own default and that the reference side needed no attribute for it. 100,000 is the
   `ip_dispatch` **process** model's documented default (its attribute block lists it with the
   symbols 5,000 / 50,000 / 100,000 / Infinity / Efficiency Mode); the **node** model overrides it,
   and a router left alone measured 2.0e-5 s per datagram, i.e. 50000. Now set explicitly on the
   reference side, so neither side depends on a default nobody read.

Neither fix is a model change: both are parameters of the two scenarios, and the second was
*verified* rather than assumed. A diagnostic run with the attribute at a deliberately different
value settles three things at once:

| explicit `Datagram Forwarding Rate` | `IP.Processing Delay (sec)` | end-to-end delay |
|---|---|---|
| 10000 | 1.0e-4 s | 0.021164 s |
| 100000 | 1.0e-5 s | 0.020894 s |

- the attribute takes effect, so it is not among the promoted attributes a value is silently
  discarded for (section 13's trap);
- the forwarding CPU charges **one** service per forwarded datagram, not two - the hypothesis that
  would have explained the measured 2e-5 s just as well at the shipped default;
- the part of **their** delay independent of the forwarding rate is 0.020864 s =
  4 * (1 ms + 4216/1e6 s), which *is* their PPP framing, measured rather than argued. It is a
  measurement of the reference simulator, not of ours.

The general lesson is worth stating as a rule: **a default nobody read is not a parameter
correspondence.** A process model's documented default is not the node model's, and a comparison
that rests on one is resting on a guess. Set the attribute, then measure that setting it changed
what you expected. The rule has a second half, which this case needed a reviewer to find: **a
parameter that was set is not a correspondence either until something shows it changed a number.**
Two parameters of this case fail that test and are now written down as such - our
`LowerLayer::Ppp`, which no compared number can see, and the two reference-side values the
generator never writes (`Type of Service` on the flow row and `QoS Information` on the interface
rows, which are the node models' own declared defaults, read back rather than set).

### Determinism, with four partitions that are really four

    ip-forward-chain: identical numbers over 7 effective configurations (1p/1t, 1p/2t, 2p/1t,
    2p/2t, 2p/4t, 4p/4t, 4p/8t)

(verbatim, 2026-12-10.) Every one of the seven requested configurations is effective here, which
no case on this branch could say before: the coax case is single-partition by construction and
reports four, and M/M/1 with one chain only ever occupies two. A line of five nodes with a millisecond of
lookahead on every link is genuinely cuttable, so a *protocol* model is run four ways here - and
all ten seeds in all seven configurations give bit-identical numbers.

### The shape check, which the coax case made mandatory

Section 6 ended with "a statistic's *shape* has to be compared on the series, not on a reduction"
(issue E-V5: their `Ethcoax.Load` is a held level, ours an impulse, invisible to every reduction
that case used). Done here, and this time the two sides agree:

* **the sample instants coincide to the picosecond**: first delivery at t = 1.020894 s on both
  sides, and r2's processing-delay series spans [1.010452, 99.990452] s on both
  (`netlab-validate inspect-export` on the staging file against `netlab-validate run-stats` on
  ours);
* **both write a rate statistic as a sample followed by a zero at the same instant**: their
  generator's `Traffic Received (bits/sec)` carries 9900 samples for 4950 datagrams with min 0 and
  max 4000, the router's two `(packets/sec)` carry 9900 each with min 0 and max 1, and each ends at
  the same instant as the one-per-datagram delay series beside it, so the zero sits on its sample's
  own instant. Ours carry 9900 over the same spans. A `time-average` would therefore
  agree too - which is what the coax case's `Load` does not;
* **the counts agree exactly**: 4950 delay samples, 4950 hop counts and 4950 processing delays per
  router on each side, i.e. 99 s at 50 packets/s.

### What this case does not establish

It is one operating point and the queue-free one: every queue in the chain is empty, so the case
pins the forwarding path's *fixed* costs (route lookup, TTL decrement, one CPU service per hop,
per-hop losslessness, and that the delay is four hops and three services and nothing more) and
says nothing about the queue discipline under load. It does not pin our own PPP framing or the
cost of one hop, for the reason given above.
Fragmentation, TTL expiry, ICMP, multipath and QoS are not reached at all. The loaded point is the
natural next case, and it does **not** come for free by lowering `interval_s`, as this section
first claimed: at 4216 bits and 1 Mbit/s the runner's own load guard refuses any `interval_s`
below 8.432 ms, while the forwarding CPU's queue needs about 10 us, so the link rate has to be
raised (above 422 Mbit/s for `interval_s` = 2e-5 s) or the payload cut at the same time, on both
sides. Loading the *link* instead is what our side cannot model today at all: with the
serialisation folded into a constant stream delay there is no link queue to fill, so that case
needs a transmitter module or a per-hop output queue first - new tooling, not a parameter.

One statistic is deliberately left out of the comparison rather than compared badly:
`IP.Processing Delay (sec)` at the *hosts*, which ours registers as 4951 zeros and theirs was not
probed for; "zero against unmeasured" is not a comparison. That neither side charges a host
service rests on two things instead, and on the second one only since the review: the delay
decomposition (the fixed part is 4 hops and 3 services, not 5) and the reference host node
model's own declared forwarding rate, which is Infinity - read back from the written model
alongside the 100,000 the generator sets on each router (`sim/docs/ip.md`).

### One tool change came out of it

`netlab-validate parse-export --case <id>` now writes the same three provenance lines
`capture-reference` does - `captured-by`, `statistic-selection` and `case-duration`. Without
`case-duration` the harness cannot check that a captured reference came from runs of the case's own
length and says so in a warning on every comparison, so a reference *re-derived offline* from
staging files was weaker than the capture it reproduces byte for byte. The selection string now has
one definition (`opnet_statistic_selection`) used by both routes.

---

## 15. The UDP application comparison: `udp-app-throughput` (2026-12-10)

The whole stack above the link, end to end: a video-conferencing application on one node sending a
constant 1000-byte frame every 100 ms through TPAL, UDP and IP across a router to a peer
application two hops away. Nine statistics in three layers, ten seeds, **9 pass, 0 fail** - seven of
the nine exactly equal as doubles, the two delays 5.2825e-15 s apart against a 3e-14 s band - and the
case's own numbers never moved: they were committed with the analytic reference before the
reference scenario existed. Nine statistics are not nine independent facts, and the case notes now
count them: four quantities can move independently (the frame rate, the UDP datagram size as the
80 bytes/s the UDP rates exceed the application's, the end-to-end delay, and the equality of the
sending and receiving side), cross-checked nine ways - the value of the layering is that the three
rates differ from each other by exactly the header sizes the delay arithmetic assumes. The case notes are `sim/validation/cases/udp-app-throughput.md`; the
scenario builder and the capture driver live outside this repository with the rest of the reference
tooling (`~/netlab-oracles/opnet/ema/src/nludp.em.c`, `nludp_capture.sh`).

### Four things this capture measured that section 13 did not know

1. **A value whose EMA property type does not match the node model's own attribute definition is
   discarded silently, and the definition's default takes its place.** Section 13 says the names
   must match; the types must match too, and getting one wrong costs a whole run with no
   diagnostic anywhere. Measured both ways in one scenario: `Selection Weight` in the destination
   preference is an *integer* and a double written there read back as the definition's default
   `10`, while `Service Status` is a *toggle* and an integer 1 written there read back correctly as
   `Enabled`. The way to find a leaf's type is the same as the way to find its name - generate the
   EMA code for a shipped model that has it and read the `data type` of its properties object
   (0 integer, 1 double, 2 toggle, 3 string, 5 compound).
2. **A destination is matched by transport address, not by node name.** The reference's
   transport-adaptation layer matches the host name an application asks for against the TPAL
   address of each registered service, and that address defaults to the node's *hierarchical*
   name. A scenario that names the node in its destination preferences therefore matches nothing:
   every statistic is registered, none is ever written, the run completes with no error and 246
   events in 15 s, and the only trace is one DES log entry at the profile's start time. The fix is
   to set the server's address attribute explicitly to the name the scenario uses.
3. **A never-written statistic still gets a summary row, but a never-REGISTERED one does not** -
   and the difference is the fastest diagnosis in the toolbox. In the failed run the two statistics
   belonging to the client's application had no row at all in the `-vector_header` export while
   every other probed statistic had an empty one, which said immediately that the client had
   created no application instance rather than created one that sent nothing.
4. **The DES log is readable from Linux without any tool.** `-log_file <tag>` leaves
   `<tag>.olf.dir` in the model directory, holding one `.ot` table and a `log_info` index; the
   table is binary but the entry texts inside it are plain, so `type <tag>.olf.dir\*` redirected
   into the shared folder and read with `strings` gives every ERROR/CAUSE/SUGGESTION block the run
   wrote. Three of the four facts above came out of that file. A batch run that "completes and
   records nothing" should be read there first.

### The contamination a default cost, and why it is not a disagreement

The reference's router runs a dynamic routing protocol by default. Its updates reach the hosts over
UDP, and the host's UDP counts a received datagram *before* it checks whether anything is bound to
the port, so each update is counted and then discarded. In the first complete ten-seed capture
exactly one update fell inside the measurement window in every one of the ten seeds - at a
seed-dependent instant (the first update between 5.051 s and 9.693 s depending on the seed, the
second exactly 30 s later, so always one in the warm-up and one in the window) - and moved one
compared statistic from 10080 to 10080.577777777778 bytes/s, i.e. by one 44-byte update plus its
8-byte UDP header over the 90 s window. One update per seed, so the contaminated value is the same
in all ten. The other eight statistics were untouched, and so were both delay series: the two
captures' raw exports differ in six lines per seed, all of them inside that one statistic.

Those seed-dependent instants are also the evidence that the ten seeds really do reach the
reference's random streams. With the protocol switched off nothing in the scenario is random and
sd = 0 is the expected answer rather than a sign that the seed was ignored; the capture that leaves
it on shows the same seeds moving a modelled quantity by up to 4.6 s.

Our scenario has no dynamic routing protocol (the router has both subnets directly connected and
the hosts use their default route), so this was a scenario non-correspondence and not a model
difference, and the honest repair is on the reference side: every run in the capture now passes
`-"IP Dynamic Routing Protocol" None`, which is recorded in the `meta command` line of the
reference file. Measured: `None` and `BGP` both leave the statistic carrying nothing but the
application's own datagrams. The ten-seed capture with the default is kept as well, so the 0.5778
bytes/s is reproducible from staged text without a VM and the decision can be re-examined.

The general lesson is the one this project keeps paying for: **a default on the reference side is a
parameter of the comparison.** The coax case learned it for the probe capture mode, the TCP case
for a link's data rate, this one for a routing protocol nobody asked for.

### Two of our own models confirmed by somebody else's numbers

Both were already implemented the way the measurement says, which is the only kind of confirmation
worth having - the numbers were not consulted while writing them:

* **the 64-byte minimum Ethernet frame, with the preamble outside it.** The application's SETUP
  packet is 36 bytes with its headers, 496 bits with the MAC overhead - under the minimum. Its
  measured TPAL session delay is 0.00023151999999993 s, and `2 * (576/1e8 + 1e-4) + 1/50000` is
  0.00023152: 576 bits = the 512-bit minimum frame plus the 64-bit preamble.
  `netlab::ethernet::kMinFrameTotal` is 576.
* **UDP counts a received datagram before the port lookup**, which is what the discarded routing
  updates show; `sim/modules/udp/src/udp.cpp` writes both receive statistics at the top of its
  ARRIVE path and only then looks the port up.

### What the independent review of this case changed (2026-12-10)

The case was then attacked by a reviewer who regenerated the reference scenario, re-read every
attribute and re-ran the seeds. One attribute genuinely did not correspond, and it is the kind this
harness exists to find: our runner wrote the video application's **incoming** (reverse) frame size
as the zero constant while the reference generator writes the same 1000 bytes as the forward stream.
It moved no number - the reverse frame is 9.5 s before the window and our hops are constant delays -
but it was a false correspondence claim in the notes and a trap underneath: the reference's parser
leaves an application with a zero frame size in *either* direction undefined, so a scenario built
from that recipe runs silently empty. Both frame sizes are now built from the same parameter, the
rule is pinned by a test, and our own parser's missing rule is written up as issue A-V1 in
`sim/docs/apps.md`. Both profile `Duration` fields are set explicitly as well, as the generator
writes them; that also took our side's last writes off the window's upper edge.

Six claims had to be re-measured rather than reworded, which is the general lesson worth keeping:
a number quoted from a run that no longer exists is not a measurement. The "us" column of the case's
verdict table was the closed form and not our simulator's own value (0.00038863999999999663, 3.4e-18 s
from the closed form, not 0); the routing-protocol override was credited with removing a 10.4 us
excess on the first frame, which both captures show identically present with the protocol on and
off; the two captures were said to differ in exactly one *line* (it is one statistic, 11 lines, and
six raw lines per seed); the in-window update was said to be at one instant in all ten seeds (it is
seed-dependent, 5.051 s to 9.693 s plus 30 s); the discriminating alternative in the 576-bit
Ethernet confirmation was arithmetically wrong (496 bits gives 0.00022992 s); and `analytic.ref`
still said six of nine were exact instead of seven - now checked against the count by a test. The
case's claim of nine statistics is also qualified: they are four independent quantities,
cross-checked nine ways.

### Why one VM batch and not a hundred

The VM is single-threaded and shared. During this capture its queue was eight batches deep and a
single `winrun` round trip took minutes, so a hundred and ten round trips was not an option. A
`cmd.exe` line is capped at 8191 characters, which is a quarter of what ten seeds of eleven
commands need, so `nludp_capture.sh run` writes a **batch file** into the shared folder, and the one
`winrun` call copies it into the model directory and calls it. Two further habits that this run
turned into rules: redirect everything to a file in the shared folder rather than relying on the
round trip's stdout, because a `winrun` that times out deletes the output it was waiting for; and
name every scratch file with the case's own prefix, because the model directory is the only
directory the simulator searches and it is shared with every other agent.

---

## 16. A routing table is not a statistic: the OT channel, and the RIP comparison (2026-12-10)

Everything in sections 12 and 13 is about *vector* statistics: a probe collects a series of
(time, value) samples and the converter turns it into text. The first routing-protocol case,
`rip-convergence`, needed something that route has no answer for. **A routing table is not a
series.** No probe can collect it, nothing about it is a sample, and the strongest single piece of
evidence a routing comparison can produce - "both simulators converged to the same table, metric
for metric" - is therefore not reachable through the probe route at all.

The reference publishes it somewhere else: every `ip` module writes its forwarding table into the
run's **object table (OT) report file** when the simulation attribute
`IP Routing Table Export/Import` is 1, and the installation ships a converter, `op_res_to_xml`,
which turns that file into XML. So the harness grew a second capture channel beside the first.

### How it is captured

    op_runsim ... -"IP Routing Table Export/Import" 1 -"RIP Sim Efficiency" 0
    op_res_to_xml -res <net>-DES-<n>.ot -xml <path>

and the XML, behind a provenance block of ours, is a *staging file* exactly as a converted vector
export is. Parsing is a separate offline step (`netlab-validate parse-rtables`), so a parser fix
re-applies to an old capture without touching the VM - the same rule section 12 states for the
vector channel.

**MEASURED: a simulation attribute IS settable from a batch run.** An unknown `-name value` pair
on the batch runner's command line becomes a model preference, which is where the kernel's
simulation-attribute lookup reads from. That is what makes both of the preferences above possible,
and it is why `ValidationCase::opnet_sim_attrs` exists: a case can declare the attributes its
reference run needs, the VM driver appends them last (so nothing the harness sets can be
overridden by accident) and the captured file records them in its header.

**MEASURED: the report is written at the END of the simulation and nowhere else.** There is no
periodic export and no way to ask for one mid-run. A case that wants the table at *n* instants -
`rip-convergence` wants three: before its link break, while the break is still propagating, and
at the end - must therefore run each seed *n* times, at those durations, with every other
preference identical. Each shorter run is bit-for-bit the first part of the longest one, which is
what makes the snapshots comparable with each other as well as with ours.

**MEASURED: what a row carries.** `DestAddr`, `RouteMetric`, `NextHopAddr`, `NextHopNode`,
`OutgoingIfc`, `SrcProto`, `AdminDist`, `InsertTime` - which is the whole of what a routing
protocol's correctness is about, *including when each route was installed*. The scanner also has
to survive a nested `NextHopNode.HOTLINK` element that is not a cell, blank filler rows, and a
trailing "gateway of last resort" row that is not a route.

### What the channel can and cannot time

`InsertTime` timestamps route **installs**. Reduced per node - the latest install time over the
rows one protocol owns - it is the instant that node's table last changed, i.e. when it reached
the converged state the snapshot shows, and `rip-convergence` compares exactly that against our
own FIB's insert times.

It does **not** timestamp withdrawals. That looked at first like the end of the matter for a link
break - re-convergence is mostly withdrawal - and it is not, because **a poisoning is an
install**. MEASURED 2026-12-10 with a duration grid: when a triggered update arrives carrying
metric 16 for a prefix a router already holds, the reference re-installs that row at metric 16 and
re-stamps its `InsertTime` with the instant the update arrived, then flushes it exactly one route
timeout (60 s) later. So for the whole of that timeout the propagation of the break is in the
table *and* timestamped, and the way to read it is a third snapshot taken inside the interval -
which is what `rip-convergence` does, and how it came to measure the reference's own
triggered-update delay distribution instead of assuming it. **A snapshot is cheap**: one run per
seed at the chosen duration, about 0.8 s of VM time each, so a case wanting a mid-run table should
take one rather than reason around its absence.

Two limits remain. A router that **detected** the failure itself deletes what it had learned
through the dead interface without poisoning anything, so it publishes no instant at all - and a
missing install time must be refused rather than read as 0, which `add_rtable_time_samples` does,
because a zero would drag a timing distribution towards the start of the run. And the column is
only comparable where both simulators mean the same thing by it: ours keeps a changed route's
original stamp (issue R-V2 in `sim/docs/rip.md`), so for that one statistic `rip-convergence`
compares the metrics and not the times. What it establishes about re-convergence with and without
them is in `sim/validation/cases/rip-convergence.md`.

### The trap: a result-set name can make the converter write nothing

**MEASURED, and it cost three complete captures.** With `-net_name NLRIP5`, a result set named
`NLRIP5-s<seed>` makes `op_cvov` export **nothing at all** - no output file, no diagnostic, exit
status 0 - in **both** `-vector_data` and `-vector_header` mode, from a container that an
otherwise identical run had just produced in the same directory. The same run recorded into
`NLRIP5s<seed>` or `NLRIP5_s<seed>` exports normally, and `op_res_to_xml` writing to the same
output directory worked throughout, which is what ruled out a permissions or path problem.

This is **not** simply "a hyphen": the eth case's `NETLAB-ethcoax4-s1` works, and that is the name
`sim/tools/opnet/fetch_reference.sh` builds (`${net_name}-s${seed}`). The trigger is not
characterised. What is certain is the failure mode, and it is the dangerous kind - a silent empty
export rather than an error - so:

* a capture must check that every export file it expected is non-empty before assembling a staging
  file (the RIP capture script does, and that is how this was caught);
* when a conversion produces nothing, **suspect the result-set name before the pattern**. The
  pattern was the first suspect here and it was innocent.

### The two-channel reference file

One `opnet.ref` carries both: `parse-export` writes the probe-collected statistics, then
`parse-rtables --merge` adds the routing-table numbers to the same file. Each channel records its
own provenance in `meta` lines, including the exact converter command line per seed and per
snapshot, so which number came from which channel is never a guess.

---

## 17. The OSPF convergence comparison: `ospf-convergence` (2026-12-10)

The first case this project compared against the reference simulator was deterministic on both
sides and tested one link's physics. This one is a protocol: four routers in one OSPF area 0 over
five point-to-point links, each router starting its OSPF process at a `uniform (5, 10)` s draw,
forming an adjacency on every interface, exchanging databases and running SPF - and then, at
120 s, one link fails and the network re-converges. Every parameter of the two scenarios is
justified against the other in `sim/validation/cases/ospf-convergence.md`; what belongs here is
what was measured, what it establishes, and what it cost.

### The verdict

Ten widely separated seeds on each side - the same list, so the samples are paired - window
`[60.005, 240.005)` s, our side through the real `ip` module, the reference side through
`-probe NLOSPF-conv4` with the simulation attributes `IP Dynamic Routing Protocol` = OSPF and
`IP Routing Table Export/Import` = 1:

| statistic | reduction | reference | ours | difference | band | verdict |
|---|---|---|---|---|---|---|
| `r1.ospf` `OSPF.Traffic Sent (bits/sec)` | sum | 23488 ± 362.0 | 23296 ± 271.5 | -192 bits, -0.82 % | 4 % | pass |
| `r1.ospf` `OSPF.Traffic Sent (bits/sec)` | count | 116 ± 1.886 | 115 ± 1.414 | -1 write, -0.86 % | 4 % | pass |
| `r1.ospf` `OSPF.Traffic Received (bits/sec)` | sum | 23001.6 ± 198.3 | 23232 ± 313.5 | +230.4 bits, +1.00 % | 4 % | pass |
| `r2.ospf` `OSPF.Router Convergence Duration` | mean | 5 s, sd 0 | 5 s, sd 0 | 0, bit-identical | 1 ms | pass |
| `r1.ospf` `OSPF.Router Convergence Duration` | mean | 5 s, sd 0 | 5 s, sd 0 | 2.8e-13 relative | 1 ms | pass |

plus three structural numbers against the closed form: `8 pass, 0 fail, 0 inconclusive, 0 without
reference, 0 error`.

**Five rows, three quantities, and the p-values are nominal.** Two corrections to how that verdict
line should be read, both measured after the capture and both recorded in the case notes:

* `sent|sum` and `sent|count` are **exactly collinear** in this scenario (the window holds the
  same six non-Hello packets on both sides, so `sum = 23104 + 192 (count - 114)` identically, and
  the harness prints the same difference p for the two rows), and the two convergence durations are
  **the same constant** - the SPF delay, because the convergence rule's idle timer cancels out of
  `duration = (now - tau) - start` when the timer is armed at `activity + tau`. So the five
  reference-side rows carry two independent random quantities (how many jittered Hellos r1 sends
  and receives) and one deterministic constant, which the case's own verdict paragraph now says.
  The real strength is elsewhere: the per-sample histogram below, and eighteen exact per-prefix
  costs out of the reference's own tables.
* The reference side's **ten seeds are not independent replications**. r1's first write instant is
  its `uniform (5, 10)` s process-start draw, and over the nine seeds 9001…73001 that draw is
  affine in the seed - `5.8548 + 3.6034e-05 · seed`, R² = 0.99952, no residual over 30 ms - so an
  arithmetic seed list sweeps the start phase instead of sampling it: this list covers 2.796 s of
  the 5 s support with a spread of 0.907 s against the distribution's 1.443 s. The TOST and Welch
  p-values the harness prints (3.65e-5 / 7.36e-5 / 1.43e-5 and 0.198 / 0.198 / 0.068) therefore
  have no valid interpretation, and the direction of the error is known: a deflated spread deflates
  the standard error and makes TOST too eager. Scaling the reference's sd by 1.443/0.907 - the
  crudest defensible correction - moves the three TOST p-values to 1.3e-3, 2.1e-3 and 5.7e-5, so
  the equivalence survives; the pass rests on that, on the declared band, and on the histogram,
  not on the nominal p. The restricted range does not explain the measured differences either: the
  reference's mean draw is 7.4962 s against 7.5, and the compared count rises 1.613 writes per
  second of phase, i.e. a bias of 1.2 bits where the measured difference is -192.

The two convergence durations are deterministic on both sides - all ten runs of each give exactly
5 s - so they take the exact branch of the verdict rule, no t-test involved, and the sampling
problem cannot touch them. Neither can it touch the eighteen per-prefix costs.

**What the durations hide, and what it measures.** A duration is a difference, so anything common
to both ends of the cycle cancels. The absolute instants do not, and putting them side by side
turns the one parameter that cannot correspond into a number: r2's cycle, which has no packet in
it, closes at **125.000000 s on both sides exactly**, while r1's closes at 125.0011224 s on the
reference's side and 125.0010000 s on ours - a seed-independent **122.4 µs**, which is also exactly
the gap between the two sides' arrival of the first flooded LS Update (120.0011224 against
120.0010000 s, i.e. propagation plus serialisation against propagation alone; 122.4 µs is 1224 bits
at l12's 10 Mbit/s). It shifts the cycle's opening and closing instant together, so it cancels in
the duration - which is why the durations agree to 2.8e-13 relative instead of differing by 0.1 ms,
and why the 1 ms band on them is conservative by construction rather than by luck. The band is
therefore not being exercised, and the agreement is evidence about this regime - one disturbance,
one SPF run - and not about the convergence rule to a millisecond in general.

**The bands were declared before the capture** (they are in the commit that predates it) and are
untouched by it: 4 % relative on the traffic numbers, about three standard deviations of our own
measured spread, and 1 ms absolute on the durations, which is the bound the one parameter that
cannot be made to correspond - the reference serialises a packet onto the link and our streams do
not - puts on a cycle boundary. The measured differences sit 4.0x to 4.9x inside the traffic bands.

### Three statistics agreeing is weaker than it looks; the series is where the strength is

Issue E-V5 of the first comparison is the reason: a statistic can agree under four reductions and
be 100 % wrong under a fifth, because a reduction cannot see the signal's *shape*. So r1's two
traffic series were compared sample by sample as well - every non-zero write in the window, over
all ten seeds, bucketed by packet size:

| packet size | sent, reference | sent, ours | received, reference | received, ours |
|---|---|---|---|---|
| 352 bits | 20 | **20** | 30 | **30** |
| 384 bits | 520 | 515 | 514 | 520 |
| 608 bits | 20 | **20** | 10 | **10** |
| 800 bits | 20 | **20** | 20 | **20** |
| total | 580 | 575 | 574 | 580 |

The two simulators use **the same four packet sizes and no others**, and every count but the
384-bit one is identical. 352 bits = 44 bytes is ambiguous - header plus one LSA header, or header
plus an empty Hello body - and in this window it is always the **LS Acknowledgement** on both
sides, which their own per-message-type series settle: all 515 of our Hello writes in the window
are 384 bits, our 20 352-bit writes are multicast acknowledgements (seed 1: t = 122.96168 and
123.19727 s), and the reference's 352-bit writes all fall in 122.5…123.5 s, right after the
120.001 s flood, never at the ~10.5 s Hello cadence. An empty Hello cannot occur in a window that
opens at 60.005 s with every adjacency Full. So that column pins the acknowledgement's geometry and
the delayed-acknowledgement count (2 sent, 3 received per run, identical), and the 32-bit
neighbour-list entry is **not** pinned by this comparison - the earlier text here said it was. 608
and 800 bits are the LS Updates of the re-convergence, and their counts matching to the unit - 20 sent
and 10 received of one size, 20 each way of the other, over ten runs - says the flooding carries
the same LSA bodies in the same number of packets at both ends. The 384-bit column differs by 5
packets in 520 one way and 6 the other, which is the random quantity the seeds exist to average: a
steady-state Hello goes at `now + 10 + uniform (0, 1)` s, so a 180 s window holds 17 or 18 of them
per interface depending on phase.

**The histogram reproduces the compared sums exactly, which closes the loop.**
`20·352 + 520·384 + 20·608 + 20·800 = 234880`, over ten seeds, is 23488 - the reference's own
compared mean to the last digit; `20·352 + 515·384 + 20·608 + 20·800 = 232960` is our 23296;
`30·352 + 514·384 + 10·608 + 20·800 = 230016` is their 23001.6 and
`30·352 + 520·384 + 10·608 + 20·800 = 232320` is our 23232. And twice the packet count is the
write count, 116 and 115. So the two *sent* comparisons have exactly **one** degree of freedom
between the two simulators - how many jittered Hellos the window happens to hold - the received one
has a second, and every other term in them is identical. A 0.8 % difference that could have been a packet-size error, a missing
acknowledgement or a double-counted update is none of those: it is the Hello phase, and the
arithmetic says so rather than the argument.

### The costs, which had to be exact, are exact

An OSPF cost is a deterministic function of the reference bandwidth and the link rate, so
"approximately equal" would be meaningless for it. The reference's own converged routing tables
come out as text through `IP Routing Table Export/Import` = 1 and `op_res_to_xml`; over the ten
runs the whole network's routes, metrics, interfaces and next hops are identical in every run (the
bring-up *insertion times* are not - they follow the random process start - and only the
post-failure ones, 120.000 s adjacent and 125.001 s two hops away, are seed-independent), and
**all eight OSPF-learned per-prefix costs agree exactly** with the case's own Dijkstra (r1: 60;
r2: 60, 50, 70; r3: 50, 70; r4: 60, 60). The failed link's prefix is absent from every router's
table in every run, so the withdrawal is measured too.

One extra reference run at `-duration 100.005` - before the failure - adds the **intact** table,
which the ten 240 s runs cannot show: the failed link's prefix is withdrawn from all of them, so
they cannot even say which subnet the reference gave that link or which end got `.1`. Its ten
OSPF-learned rows agree exactly as well (26, 46; 60, 50, 36; 26, 70; 46, 60, 36), so the whole
intact cost table of the case is measured and not only recomputed: **eighteen exact per-prefix
agreements over two topology states**. None of them are statistics and none can enter an
`opnet.ref`; both tables are in the case notes with their provenance, and pinned keyed by prefix in
`sim/modules/validate/tests/test_case_ospf_convergence.cpp`.

That test exists because the address map was the one thing this case got wrong and did not notice:
our interfaces carried *a* consistent set of literals, but not the reference's (ours numbered the
subnets in link order; the reference's order is l12, l41, l13, l23, l34), so the eight costs agreed
only because the comparison was in fact matched by **link** while the notes claimed it was matched
by prefix. Re-addressing our side to the measured map left all eight compared numbers unchanged,
which is now the evidence that nothing compared depends on the literals.

### What disagrees

One thing, and it is outside the compared window by a design decision taken before the numbers
were read: **the bring-up convergence cycle**. The reference writes a duration of 25 s in nineteen
of twenty (router, seed) pairs and 15 s in the twentieth - always a whole multiple of the 5 s SPF
delay - while ours writes a continuous 20.13 to 24.91 s and closes the cycle at exactly
t = 30.000000 s in every single run. The re-convergence cycle of the same runs agrees exactly, so
the difference is in how a *cascade* of LSA installations spread over seconds sets the routing
table's next scheduled SPF time, not in the convergence rule or the timers. Quantified as issue
**O-V2** in `sim/docs/ospf.md`, with the smallest scenario it is known to reproduce in (this one,
window moved to [0, 60) s - not minimised further, as the issue says). Nothing was tuned and no band was touched.

Two quantities are **not compared** rather than compared loosely, and the case notes list all
eight such gaps - including two added on review: the Hello's empty form (and with it the size of a
neighbour-list entry, which the window cannot see because every Hello in it carries one neighbour)
and the whole bring-up exchange. The two quantities are the router-LSA count and the route
count/cost-sum pair. Ours
are read out of the OSPF protocol's own routing table; the reference exports its IP *forwarding*
table, in which a router's own interface prefixes are `Direct` routes of metric 0 and carry no
OSPF cost at all. Comparing 4 routes against "one OSPF route and three Direct", or a cost sum of
160 against 60, would be comparing two different tables, so both stay analytic-only and the
channel that would make them comparable (a per-router `OSPF Link State Database` export attribute)
is named in the case notes for the next case to open.

### What it cost, and the two facts worth keeping

**A promoted attribute that does not match is silent.** Section 13 names this trap; this case paid
it. The `Failure Recovery` node's `Link Failure/Recovery Specification` was written with
`Failure/Recovery Modeling` as the first pair of the same attribute-setting call, declared as a
symbol-mapped toggle and set by contents, where the installed node model promotes a plain toggle
whose own default is already `Enabled`. The result was a scenario that ran to completion,
converged, recorded 5000 events and plausible traffic - and never failed the link. What said so
was not the model file but **the run's own statistics**: r1's `Traffic Sent` series held nothing
but 384-bit Hellos across t = 120 s and its `Router Convergence Duration` held one sample, the
bring-up, in a 240 s run whose specification said a link failed at 120 s. That the bad pair also
*took the rest of its varargs list with it* is a plausible mechanism and not a measurement - the
two mistakes were corrected together and never isolated - and the case notes now say so. Reading
the written model back through the generator and looking for the attribute beside its object's
`name` is **not** a check either: the generated program is ~250k lines, a promoted attribute's
assignment sits far from that block, and the read-back shares the write's own model shortage, so
it is not independent evidence of anything. (The model write reports that model files are missing,
naming every shipped node and link model the scenario refers to, and warns that the written network
will lack attribute data as a result; reproduced 2026-12-10 by regenerating the scenario under a
throwaway name, and benign - the regenerated scenario reproduced seed 1's four staged series byte
for byte.)

**Both routes to an `opnet.ref` must write the same provenance.** This capture came in through
`parse-export` rather than `capture-reference`, because the VM runs one batch at a time and is
shared: `capture-reference` would have made sixty queued round trips for ten seeds, while a batch
assembler outside the repository makes two. `parse-export` wrote none of the case-dependent `meta`
lines, so the reference carried "the captured reference carries no `meta case-duration` line" and
had permanently lost the guard that refuses a comparison whose window or run length changed after
the capture. `add_case_provenance` is now shared by both routes and pinned by a test. The
assembler is not a shortcut around the harness: it calls `nl_stage_header` out of
`sim/tools/opnet/lib.sh`, so its staging files and the harness's cannot drift apart, and the
numbers are derived by the same `parse-export`.

## 18. The point-to-point link comparison: `ptp-link-throughput-delay` (2026-12-10)

This is the smallest case in the suite and the last one whose reference-side statistic names were
open. One host sends one 1000-bit packet every 10 ms over a 1 Mbit/s point-to-point link with a
2 ms propagation delay, and the peer sinks them: no protocol, no queue, no contention, nothing
random on either side. A disagreement here could only be the link pipeline itself. Every parameter
of the two scenarios is justified against the other in
`sim/validation/cases/ptp-link-throughput-delay.md`; what belongs here is what was measured and
what it establishes.

### The verdict

Ten sampled seeds on each side - the first ten four-digit decimal blocks of pi, the same list in
the same order, so the samples are paired - window `[10.005, 100.005)` s, the reference side
through `-probe NLPTP-link1` and no simulation attribute at all:

| statistic | reduction | reference | ours | difference | band | verdict |
|---|---|---|---|---|---|---|
| `l1` `point-to-point.throughput (bits/sec) -->` | sum/time | 100000 | 100000 | 0 | 1e-4 | pass |
| `l1` `point-to-point.throughput (packets/sec) -->` | sum/time | 100 | 100 | 0 | 1e-6 | pass |
| `l1` `point-to-point.utilization -->` | time-average | 10.000000000012609 | 10.000000000001512 | -1.1097e-11 | 1e-6 | pass |
| `l1` `point-to-point.queuing delay (sec) -->` | mean | 0.001000000000001262 | 0.0010000000000000501 | -1.2119e-15 s | 3e-14 s | pass |
| `l1` `point-to-point.queuing delay (sec) -->` | max | 0.00100000000000477 | 0.001 | -4.7701e-15 s | 3e-14 s | pass |
| `r1.sink` `Traffic Sink.End-to-End Delay (seconds)` | mean | 0.0030000000000001133 | 0.003000000000000101 | -1.2143e-17 s | 3e-14 s | pass |
| `r1.sink` `Traffic Sink.End-to-End Delay (seconds)` | max | 0.00300000000000011 | 0.003 | -1.0972e-16 s | 3e-14 s | pass |
| `r1.sink` `Traffic Sink.Traffic Received (packets/sec)` | sum/time | 100 | 100 | 0 | 1e-6 | pass |
| `s1.src` `Traffic Source.Traffic Sent (packets/sec)` | sum/time | 100 | 100 | 0 | 1e-6 | pass |

`summary: 9 pass, 0 fail, 0 inconclusive, 0 without reference, 0 error`. Four of the nine are
exactly equal as doubles; the other five differ by the double-grid artefact every case in this
document has met, three orders or more inside bands sized from the arithmetic before the capture
was taken.

The last two rows are new on 2026-12-12: the case compared seven numbers until issue **N-V2** was
settled and the link's queuing delay became the same quantity on both sides (see below). Their
reference numbers come from a RE-CAPTURE of the same scenario with a seventh export pattern added,
and the re-capture reproduced the 2026-12-10 one exactly - all 70 per-seed samples of the seven
statistics that were already compared came back byte-identical - which is what makes the two new
numbers trustworthy rather than merely new.

Both sides are deterministic and that is measured: the reference executes 60,005 events in every
one of the ten runs with byte-identical exports, and our side reports `sd = 0` on all nine.

### What this case settles for every other case: how a link statistic is named

A link statistic is the **kernel's**. It is registered in no model of the installed library - there
is not one link model file in it, and the installed point-to-point link model's own text contains
no statistic names either - so no amount of reading sources can produce its name. Section 6's rule
("export the `-vector_header` summary of one run first and read the names out of it") is not a
convenience here; it is the only method.

The case shipped for a year with an *unverified* pattern and a comment asserting the opposite
conclusion from a grep of the process models. It was settled by putting ten candidate spellings
into one probe file and running the scenario with `-probe_error_enable TRUE`, which names every
probe it cannot bind and why. The result:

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

and the composed hierarchical name the summary export then prints is

```
net.l1 [0].point-to-point.throughput (bits/sec) -->
```

So, to add to section 6's list of composed names: a **duplex link direction** statistic is
`<subnet>.<link> [<channel>].<group>.<statistic> <direction>`. The channel index belongs to the
**link** component, and the direction arrow - one space, two hyphens and `>` - is appended to the
**whole name after the statistic**, not to the statistic itself: the summary's own `Statistic`
column reads `point-to-point.throughput (bits/sec)` with no arrow in it. `-probe_error_enable TRUE`
is the cheapest instrument in the toolbox for this and should be on in every capture: it turns a
silently empty vector into a named diagnostic before a simulation is paid for.

### A window edge that had been sitting on a write instant since the case was written

The capture measured the write instants of every compared series, and three of the six are written
at exactly `k * 10 ms`: the link's throughput and utilization (at the transmission start, on the
reference side) and the generator's sent rate (on both). The case's window was `[10, 100)`. Both
edges were therefore on a write instant, which is the hazard of section 8 step 4 - 25.6 % of
measured write instants drift more than half a picosecond early, and a sample on the edge is
inside the window on one side and outside it on the other, for a one-packet difference that no
reduction can distinguish from a model difference.

It never fired, for a reason that is itself a defect: our side writes the link's throughput 1 ms
later than theirs (issue **N-V1** in `sim/docs/netmodel.md`). The window is now
`[10.005, 100.005)`, both edges moved together so the window is still a whole number of source
intervals, every closed form is unchanged, and the nearest write instant of any series is 2 ms
away. **The lesson generalises: a case that has no capture has not had its window checked**, because
the only way to know where the reference writes is to export its series. The two remaining
uncaptured cases should be assumed to have the same problem until measured.

### What the capture found: two statistics that do not mean the same thing

Both are ours, both are recorded in `sim/docs/netmodel.md` with their numbers, and both were left
unfixed when the case was written - the same treatment as the Ethernet side's E-V5, E-V7 and E-V8,
and for the same reason: the write instant of a statistic is observable behaviour, and adjusting a
model while its comparison is being written is what this harness exists to prevent. **Both are now
fixed, each on a later branch and each after its own measurement** - N-V1 on 2026-12-11 and N-V2 on
2026-12-12 - and each fix left the case's existing numbers where they were, which is the result
that confirms a fix here rather than a weak one.

* **N-V1 (FIXED 2026-12-11)**: a link direction's `throughput` WAS one impulse at the END of a
  transmission for us and a held level that starts at its BEGINNING for them (20002 rows against
  10000, in-window `count` 18000 against 9000, `mean` 500 against 1000). `sum` and `sum/time`
  agreed exactly either way, which is why those are what the case compares - and the fix leaves
  the case at 7 pass, which is the result that confirms it rather than a weak one. The series is
  now 20000 rows of the reference's shape; the two rows then still missing were a `t = 0` sample and
  an end-of-run terminator, which are the E-V8 family and are excluded by every window this harness
  uses. **The `t = 0` row landed on 2026-12-12** (section 22), which takes the series to 20001 of
  their 20002; the remaining row is the converter's terminator and is not a sample at all, so
  nothing further is missing here. The same link's `utilization` always had their shape in our code, so the defect was an
  internal inconsistency as much as a disagreement.
* **N-V2 (CLOSED 2026-12-12)**: `point-to-point.queuing delay (sec)` WAS the waiting time for us
  (0 at this load) and the waiting time plus the service time for them (exactly 1 ms, the
  transmission time of a 1000-bit packet at 1 Mbit/s). The case collected it and did not compare
  it, because two definitions are not a disagreement - and that is the one of these two that
  needed a second *measurement* before it could be decided at all: at an operating point with an
  empty queue and a fixed packet size, "wait + this packet's transmission time" and "wait + the
  previous packet's" are the same number. A loaded point with a RANDOM packet size (scenario
  `NLQ8-load`, generated from this case's own scenario program, rho = 0.8, two seeds, 30 406
  packets) separated them: the reference's sample matches "wait + **this** packet's transmission
  time" to 1.8e-15 s and the alternative is wrong by up to 1.24e-3 s, and the sample is written at
  that packet's last bit to 0 s exactly. **We adopted their definition**, which is the default
  answer for a 1:1 rebuild and which nothing in this tree argued against (nothing read the
  statistic; the wait alone remains recoverable as `queuing delay - size / data rate`, while the
  converse is not). The statistic is now the same quantity on both sides and the case **compares
  it**, under `mean` and `max`, taking it from 7 statistics to 9. The reference numbers come from
  a re-capture of this case's own scenario with the seventh pattern added; the six old values came
  back unchanged, which is what makes the new one trustworthy. Written up in full in
  `sim/docs/netmodel.md` issue N-V2.

### Three properties of the installation that the next scenario builder will meet

All three cost real time on this case and all three are now in the EMA README beside the generator:

1. **The installed point-to-point link model cannot be used in a small scenario.** It declares the
   whole routing/MPLS/background-utilisation package set, and a scenario whose only other models
   are two small node models of ours cannot resolve those symbols - the object repository fails to
   link with 67 unresolved externals, under both kernels. The code generator does not emit a
   model's package list, so it cannot be stripped by reading the model and writing it back. A link
   model built from scratch carries no package list at all, and that is the way through.
2. **A model's package list is not reachable through the model-access API.** Fifteen plausible
   attribute names were tried on the installed link model and every one was refused. When a
   from-scratch model needs a support file - here the propagation-delay stage's distance-based
   branch, which this scenario never takes - the place to declare it is the **network** model's
   external file set, which other scenarios here already set (to an empty list). The pipeline stage
   itself stays the installation's own.
3. **A module's process-model attributes are attributes of the MODULE.** Setting them as node-model
   attribute assignments is accepted without a word and stored nowhere: the written model's whole
   assignment list comes back disabled and the run uses the process model's defaults - one
   1024-bit packet per second from t = 10 s, which is 64 events in a 15 s run instead of 1500
   packets, with no diagnostic anywhere. They have to be declared on the module object first, with
   a properties object whose data type matches the process model's own definition, or the value is
   discarded silently as well. This is the same family as the promoted-attribute trap of section
   13, and it is the single most expensive mistake available in this API: it produces a scenario
   that runs, finishes, exports and is wrong.

---

## 19. The ALOHA bus: `aloha-bus-collisions`, and the case that bounded E-V6 (2026-12-10)

`eth-coax-collisions` found the project's one real disagreement with the reference simulator - our
stations collide 6.5 times less often than theirs on a loaded CSMA/CD segment, issue **E-V6** in
`sim/docs/ethernet.md` - and one case seeing a defect is not the same as knowing where the defect
is. A CSMA/CD station holds two mechanisms that can each produce too few collisions: the
**collision machinery** in the medium, where two overlapping transmissions must destroy each other,
and the **deference machinery** in the MAC, where a station must start transmitting when its own
backoff says so rather than when the medium is conveniently quiet. This case removes the second one
entirely, and that is its whole reason to exist.

The scenario: 120 **transmit-only** stations offer Poisson traffic of 1024-bit unformatted packets
to a shared bus at 1 Mbit/s, and one **receive-only** monitor taps the same bus. A station holds a
source and a bus transmitter and nothing else - no receiver, no MAC - so carrier sense is not
disabled but physically impossible, and a station transmits at the instant its source hands it a
packet. Every tap is at the same position and the medium's per-metre delay is zero, so propagation
is exactly zero and the vulnerability period is exactly two packet times. That is **unslotted (pure)
ALOHA**: loss ratio `1 - exp(-2G')` and useful throughput `S = G exp(-2G')`, with the self-exclusion
refinement `G' = G(N-1)/N` because a station's own packets are serialised by its transmitter and
cannot destroy each other. Three independent buses in one network model, one per offered load:
`G = 0.25` below the throughput peak, `G = 0.5` at it and `G = 1` past it, where 86 % of receptions
are destroyed and the medium accepts **fewer** packets than at `G = 0.25` while carrying four times
the offered traffic.

`sim/validation/cases/aloha-bus-collisions.md` is the long form - which ALOHA, on what evidence,
every parameter, how each statistic was identified, the seed list, the band arithmetic. What belongs
here is what was measured, what it establishes and what it cost.

### The verdict

Twenty-four paired seeds a side, window `[5, 45)` s, scenario `NLAL-aloha3`, four statistics at each
of three loads, all of them read off the monitor's receiver channel `mon<k>.bus_rx0.channel [0]`:

| load | statistic | closed form | reference | ours | ours vs ref | band | verdict |
|---|---|---|---|---|---|---|---|
| `G = 0.25` | offered packets (the control) | 9765.625 | 9778.42 | 9759.62 | -0.192 % | 1.50 % | pass |
| | loss ratio | 0.390937 | 0.390095 | 0.390041 | -0.014 % | 2.72 % | pass |
| | accepted packets | 5947.88 | 5962.30 | 5952.79 | -0.160 % | 1.72 % | pass |
| | accepted bits | 6090631.4 | 6105400.2 | 6095658.7 | -0.160 % | 1.72 % | pass |
| `G = 0.5` | offered packets | 19531.25 | 19517.75 | 19544.79 | +0.139 % | 0.93 % | pass |
| | loss ratio | 0.629042 | 0.629375 | 0.629089 | -0.045 % | 1.03 % | pass |
| | accepted packets | 7245.27 | 7232.81 | 7249.00 | +0.224 % | 1.42 % | pass |
| | accepted bits | 7419158.2 | 7406397.8 | 7422976.0 | +0.224 % | 1.42 % | pass |
| `G = 1` | offered packets | 39062.5 | 39091.00 | 39050.13 | -0.105 % | 0.72 % | pass |
| | loss ratio | 0.862390 | 0.863457 | 0.862909 | -0.064 % | 0.34 % | pass |
| | accepted packets | 5375.38 | 5336.94 | 5353.50 | +0.310 % | 1.79 % | pass |
| | accepted bits | 5504390.9 | 5465029.9 | 5481984.0 | +0.310 % | 1.79 % | pass |

`summary: 12 pass, 0 fail, 0 inconclusive, 0 without reference, 0 error`. The largest |difference|
of the twelve is 0.956 standard errors of the difference, the smallest 0.025; every TOST clears its
band with `p < 1.4e-4` and the difference tests give `p` between 0.46 and 0.98.

Unusually for this catalogue, **all three sides of the comparison are present for every number**.
The harness compares ours against the capture; `tests/test_cases.cpp` recomputes all twelve closed
forms from the case's own parameters, and a run against a reference tree holding only `analytic.ref`
reports the same 12 pass. The reference agrees with the closed form to 0.72 % and we agree with it
to 0.41 %.

### What it establishes about E-V6, which is the point

| offered load | destroyed receptions per offered packet, reference | ours | ours / reference |
|---|---|---|---|
| `G = 0.25` | 0.390095 | 0.390041 | **0.99986** |
| `G = 0.5` | 0.629375 | 0.629089 | **0.99955** |
| `G = 1` | 0.863457 | 0.862909 | **0.99936** |

33748 destroyed receptions per run against 33702 at the heaviest load. The same ratio in
`eth-coax-collisions` is **0.149 and 0.155**. So the medium's collision machinery and the
two-packet-time vulnerability period are right, and **E-V6 is confined to the deference
machinery** - which is where the independent audit of that case placed it (section 10 of its notes:
a deference timer expiring at the same instant a carrier arrives loses the event-key tie). Two
readings of one medium from opposite directions now agree on where the defect is, and that is worth
more than either alone.

The sharpest single line of it is geometric. E-V6's isolation table has the row "the three taps at
the SAME place (zero propagation)" reading **zero collisions**; every tap in this case is at the same
place and it reads the full ALOHA collision rate at three loads. The geometry that suppresses every
collision with a deference process in the path suppresses none without one.

### Three things this case measured that no earlier one could

* **The closed form's own error, separated from both models.** The accepted count at `G = 1` sits
  0.72 % below the finite-`N` closed form on the reference side and 0.41 % below it on ours - the
  same sign, and the residual survives conditioning each run on its **own** measured offered count
  (`+0.00088` on the loss ratio, t = 2.49). It is the declared order-`G/N` approximation of the
  ALOHA formula (0.83 % at this load), not a property of either simulator. Shipping a closed form
  means shipping the error it has, and this is the first case in the catalogue that could put a
  number on one by having two independent simulators either side of it.
* **The self-exclusion factor `G(N-1)/N`, resolved by measurement.** At `G = 0.25` and `G = 0.5` the
  capture sits 0.4 to 0.9 standard errors from the finite-`N` form and 1.9 to 3.5 from the textbook
  `N -> infinity` one. At `G = 1` it sits between them and decides nothing. A reference capture can
  therefore settle a modelling question about the *theory*, which is a use for one that none of the
  earlier cases had.
* **Which ALOHA the scenario realises, read off the numbers rather than off the node models.** The
  slotted closed form is 97, 300 and 499 standard errors from the captured loss ratio at the three
  loads; the unslotted one is 0.48, 0.42 and 2.27. The structural argument (nothing in a station
  could round a start instant up to a slot edge) and the capture agree, and neither rests on the
  other.

### The seed list is a sample, and needed no waiver

24 seeds: the first 24 four-digit blocks of the decimal expansion of `e`, in order, fixed in the
case definition and in the capture script before any number was looked at. This is a contention case
in which **every** compared number has real spread on both sides, so section 12.1's lattice would
have landed on all twelve; an arithmetic ladder was never an option here. The list passes both of
the criteria `rip-convergence` declared, measured on the list itself: longest run of equal successive
differences **1** against a limit of 4 (and 1 again on the sorted list, which is the reading that
matters - a rank-1 lattice sorted is an arithmetic progression), largest order-statistic gap **0.21**
of the support against a limit of 0.30, and Spearman's rank correlation between value and position
**-0.04**. `ValidationCase::validate()` therefore does not ask for `seeds_arithmetic_ok`, and the
case does not supply one. `tests/test_case_aloha_bus_collisions.cpp` checks all of that, so the list
cannot be replaced by a ladder without the test saying so.

24 rather than 12 or 60 is the band arithmetic run backwards: at 24 seeds the bands the measured
spreads ask for are between 0.34 % and 2.72 %, which is a real claim about every number; 60 would
cost 2.5x the VM time for a 1.6x improvement no statistic here needs.

### The bands came from the measurement, and one of them had to be widened

Every band is `5 x se(difference of the two 24-run means) / |reference mean|` with both standard
deviations measured, which is the rule `eth-coax-collisions` uses with 5 standard errors in place of
its 3 (twelve statistics at three standard errors would land two or three inconclusive verdicts per
run from the TOST machinery alone). The case first shipped with bands sized from the closed-form
per-run spread before any reference number existed; the measurement then moved ten of the twelve
**tighter**, by up to 1.7x, left one unchanged, and forced one **wider**: the loss ratio at
`G = 0.25`, from 2.60 % to 2.72 %, because the reference side's per-run spread there is 2.204 %
where a Poisson-plus-pairing argument predicted 1.786 %. That is a widening and it is recorded as
one, in the case notes section 7 with its inputs; it is 4.6 %, and the comparison it governs sits
0.025 standard errors from zero either way, so no verdict turns on it.

The general lesson is the one `eth-coax-collisions` section 6 drew and this case confirms: a
first-order argument about the per-run spread of a contention statistic is not a usable predictor.
It was right to within 1 standard error on the three offered-load controls (Poisson counts) and
wrong in both directions on the nine collision-coupled numbers.

### One open issue came out of it, and it is not about collisions

**E-V9** (`sim/docs/ethernet.md`): our bus **link's** throughput is recorded in
`Network::Impl::tx_end` once per transmission while its loss ratio is mirrored from the receiver
once per reception, so one link object publishes two statistics with two different denominators. On
the reference side the link's throughput series was sample-for-sample identical to the monitor
receiver's, i.e. it counts accepted receptions. The factor is 1.64x, 2.70x and 7.27x at the three
loads and exactly 1.00 on a lossless medium, which is why the two uncontended bus cases never saw
it. **FIXED on 2026-12-11** in the netmodel module: a bus link's throughput is now written on the
accepted-reception path beside the loss it is published next to, so the two share one denominator.
No comparison of this case ever ran through the link - all twelve numbers come off the receiver
channel, and the case's own test checks that they do - so the fix moved no verdict, and all eleven
cases still read 145 pass, 0 fail, 4 inconclusive. The isolation test that pinned the defect (the
link read 750 where the receiver read 250) now asserts the agreement instead, requiring the two
series to be identical in count and in sum, for packets and for bits.

### Cost

24 runs x 45 s on each side. The reference side is 0.06 s of VM time and about 400 000 events per
run, one batch, one summary export per seed clipped to the window. Our side is **193 s** for the
whole case, measured 2026-12-10 with a dozen other agents' builds and validation runs on the
machine - three buses of 120 transmit-only stations each, 24 times. That is the figure the
`netlab_validate_suite` timeout is sized against.

## 20. The textbook queue, three ways: `mm1-queue` (2026-12-10)

This is the only case in the catalogue where all three sides can be put beside each other on every
compared number: an exact closed form, the reference simulator, and us. The other eight captures
compare two measurements and have a closed form for some of their statistics; this one has a closed
form for all six, and its reference scenario is small enough that nothing about the model is in
doubt. It is therefore the case that says what the agreement between the two simulators is *worth*
- because here a third party knows the answer.

### The scenario, and why it had to build a node model

One node, `srv`, in subnet `mm1`, holding three modules and two packet streams:

    gen (simple_source) --[stream]--> queue (acb_fifo, one unlimited subqueue) --[stream]--> sink

`gen` draws an interarrival time and a packet size from `exponential` distributions; `queue` serves
the head of its subqueue for `size / service_rate` seconds; `sink` destroys the packet and records
its end-to-end delay. The attributes are interarrival mean 0.14222222222222222 s, size mean 1024
**bits** (the attribute of this source model is declared in bits, not bytes - the bursty source's
identically named attribute is a size in bytes, which is the kind of thing that has to be read off
the real install rather than assumed), `service_rate` 9600 bit/s, `Start Time` 0, `Stop Time`
Infinity.

This is the first scenario of the project that had to **create a node model** instead of
instantiating one: no installed node model contains an autonomous-service FIFO at all. The EMA
generator is `nlmm1.em.c` in the reference tooling tree, whose README now carries the call-level
recipe and the three traps it paid for - a module's own attributes are unknown on a fresh
node-domain module object until they are declared with a properties record (the records were read
out of EMA code generated from an installed demonstration model), a queue's `subqueue` attribute is
a compound value holding a count and a list and not a subqueue object, and the installed sink model
is the damaged one that this project has had to repair since its first capture. The written node
model was verified by regenerating EMA code FROM it and reading the attribute values back.

### How the statistic names were confirmed, before any pattern was written

One 100 s run with the probe list, one summary conversion, and read what came out. All nine probed
statistics produce a row, and the composition is the five-part one with the module in the name:

| the name the reference registers | compared |
|---|---|
| `mm1.srv.gen.Generator.Packet Interarrival Time (secs)` | yes |
| `mm1.srv.gen.Generator.Packet Size (bits)` | yes |
| `mm1.srv.gen.Generator.Traffic Sent (bits/sec)` | no (the sink side is compared instead) |
| `mm1.srv.gen.Generator.Traffic Sent (packets/sec)` | no |
| `mm1.srv.sink.Traffic Sink.End-to-End Delay (seconds)` | yes |
| `mm1.srv.sink.Traffic Sink.Traffic Received (bits/sec)` | yes |
| `mm1.srv.sink.Traffic Sink.Traffic Received (packets/sec)` | yes |
| `mm1.srv.sink.Traffic Sink.Traffic Received (bits)` | no |
| `mm1.srv.sink.Traffic Sink.Traffic Received (packets)` | no |

The two source names are new to the attested list of section 6 and are now pinned by
`tests/test_cases.cpp` like the rest. Note the group's two spellings of the time unit: the sink says
`(seconds)` and the source says `(secs)`. Guessing either would have produced a pattern that matches
nothing, which is the failure mode section 6 was written about.

### The closed form had to be corrected to match the model: it is M/G/1

Both source models compute the packet size as `ceil(<exponential outcome>)`, because a packet is a
whole number of bits. So the service time is not exponential: the rounded size `N = ceil(X)` is
**geometric** with `p = 1 - exp(-1/1024) = 0.00097608581802433774`, which makes this an M/G/1 queue
and the sojourn time the Pollaczek-Khinchine mean:

| quantity | value |
|---|---|
| `E[N]` = `1/p` | 1024.5000813802071 bits |
| `E[N^2]` = `(2-p)/p^2` | 2098176.3334147218 bits^2 |
| `E[S]` = `E[N]/R` | 0.10671875847710491 s |
| `E[S^2]` = `E[N^2]/R^2` | 0.022770979 s^2 |
| `rho` = `lambda E[S]` | 0.75036627054214389 |
| `Wq` = `lambda E[S^2] / (2(1-rho))` | 0.32062604437544445 s |
| `W` = `E[S] + Wq` | 0.42734480285254939 s |
| the M/M/1 idealisation `1/(mu-lambda)` | 0.42666666666666669 s, **0.159 % lower** |

The case cannot resolve 0.159 % at sixty replications, so the choice between the two forms decides
no verdict. It is made anyway, because the closed form worth writing down is the one of the model
the two simulators actually run. The mean packet size is compared as a statistic in its own right
precisely so that the rounding is pinned on both sides rather than assumed: `E[ceil(X)]` is 0.0488 %
above 1024, which is small but is a *shape* fact, and both sides reproduce it.

### Load, run length and seeds

`rho` = 0.75: high enough that the queue is what is being measured (at `rho` = 0.25 the sojourn time
is 97 % service time and the case would be a test of division), low enough that an 1800 s window
estimates it. The run is 2000 s with a 200 s warm-up - 34 relaxation times - and the window holds
about 12 650 packets.

Sixty replications, and the seed list is **sampled, not an arithmetic ladder**: section 12.1
measured that a ladder makes the reference's first draw a rank-1 lattice, and for a queue driven
entirely by random interarrivals that is exactly the wrong failure. The list is the first sixty
four-digit blocks of e's decimal expansion, computed rather than transcribed, and the criterion for
accepting it was declared in `sim/validation/cases/mm1-queue.md` BEFORE the capture: no run of five
successive differences agreeing to 1e-3, and no gap larger than 0.15 in the order statistics of the
normalised first draw. Measured over sixty 3 s runs: longest run of equal successive differences
**1**, largest gap **0.1158**. It passed, so it is the list and the two alternates were never run.

Two converter facts came out of the diagnostic. The first is the one section 12 already records
for probe-collected local series and this capture confirms on all five: each begins with an
`Undefined` row at t = 0 and ends with the `Vector end` terminator, neither of which is a sample.
The second is new: the summary export's **first-value column reads `Undefined`** for a
probe-collected vector while its last-value column is filled, so a run's first random draw cannot
be read from a summary at all. That is why the seed diagnostic exports a series.

### The three-way comparison

Sixty runs a side, 2000 s each, window [200, 2000) s, the same sixty seeds on the reference side
and ours. `+-` is the standard error of the sixty-run mean, as a per cent of it.

| statistic | closed form | the reference, 60 runs | ours, 60 runs | ref vs form | ours vs form | **ours vs ref** | band | verdict |
|---|---|---|---|---|---|---|---|---|
| mean interarrival time, s | 0.14222222222222222 | 0.14194695106045999 +- 0.122 % | 0.14203986603054519 +- 0.117 % | -0.194 % | -0.128 % | **+0.065 %** | 1 % | pass |
| mean packet size, bits | 1024.5000813802071 | 1023.3678149515320 +- 0.131 % | 1026.6294031597265 +- 0.100 % | -0.111 % | +0.208 % | **+0.319 %** | 1 % | pass |
| mean sojourn time, s | 0.42734480285354937 | 0.42864283668150871 +- 0.880 % | 0.43080515048474249 +- 0.842 % | +0.304 % | +0.810 % | **+0.504 %** | 5 % | pass |
| carried bit rate, bit/s | 7203.5161972045817 | 7209.9971296296299 +- 0.177 % | 7227.4122037037014 +- 0.158 % | +0.090 % | +0.332 % | **+0.242 %** | 1 % | pass |
| carried packet rate, /s | 7.03125 | 7.0456296296296275 +- 0.122 % | 7.0403240740740749 +- 0.115 % | +0.205 % | +0.129 % | **-0.075 %** | 1 % | pass |
| mean number in system | 3.0047681450640189 | derived, no counterpart | 3.0341278110917069 +- 0.904 % | - | +0.977 % | - | 4 % | pass |

    summary: 6 pass, 0 fail, 0 inconclusive, 0 without reference, 0 error
    verdict: PASS

Five of the six are against `opnet.ref`; the sixth is the derived occupancy, which no single module
publishes, and it keeps the analytic reference. The two tests each comparison runs:

| statistic | difference test, p (two-sided Welch) | equivalence test, p (TOST at the band) |
|---|---|---|
| mean interarrival time | 0.699 | < 1e-4 |
| mean packet size | 0.056 | < 1e-4 |
| mean sojourn time | 0.680 | 0.0002 |
| carried bit rate | 0.311 | 0.0009 |
| carried packet rate | 0.655 | < 1e-4 |
| mean number in system (vs theory) | 0.289 | 0.0008 |

Read the two columns together, because either alone misleads. No difference test rejects: the
largest departure is the mean packet size at p = 0.056, where the two sides differ by 0.319 % with a
standard error of 0.165 %, and six comparisons at alpha 0.05 would be expected to throw up one
borderline value by chance. Every equivalence test *does* conclude: each difference is inside its
band by a margin the data can resolve, which is the statement the case is actually making. A
difference test that fails to reject is not evidence of agreement - it is usually evidence of a
small sample - and this case was sized so that it would not have to rely on one.

The band arithmetic, measured rather than chosen, with the rule (four standard errors of the
difference, rounded up to the next whole per cent) declared before the reference numbers existed:

| statistic | per-run sd, ours | per-run sd, theirs | se of the difference at n = 60 | 4 se | band |
|---|---|---|---|---|---|
| mean interarrival time | 0.908 % | 0.944 % | 0.169 % | 0.68 % | 1 % |
| mean packet size | 0.773 % | 1.015 % | 0.165 % | 0.66 % | 1 % |
| mean sojourn time | 6.518 % | 6.815 % | 1.220 % | 4.88 % | 5 % |
| carried bit rate | 1.227 % | 1.368 % | 0.237 % | 0.95 % | 1 % |
| carried packet rate | 0.893 % | 0.946 % | 0.168 % | 0.67 % | 1 % |
| mean number in system | 7.002 % | - (derived) | 0.904 % (one side only) | 3.62 % | 4 % |

The sojourn-time band is ten times the next widest and that is a property of the quantity, not a
concession: at 75 % load the per-run mean sojourn time has a 6.5 % spread, 53 times the variance an
iid sample of the same 12 650 sojourn times would have, because a busy period correlates everything
inside it. This is also the one place where the two sides' *variances* are worth as much as their
means: 6.518 % against 6.815 %, and within 0.15 percentage points on three of the other four. Two
simulators can hit the same average from differently shaped processes; these two have the same
estimator variance as well, which is what running the same stochastic process looks like.

### The shape check

A mean can agree for the wrong reason, so the series were checked for shape before the numbers were
believed (the rule section 12 added after the coax case):

| what | why it is checked | ours, 60 runs | the reference, 60 runs |
|---|---|---|---|
| packets generated / received in the window | that nothing is lost: the subqueue is unlimited, so a shortfall beyond the handful in the system at the end would be a drop | 845 000 / 844 781 (219 in the system at the end), 760 355 in the window | 845 320 / 845 132 (188 left), 760 928 in the window |
| **fraction of arrivals served immediately**, against `1 - rho` | this is an M/G/1 *identity*, not a formula: the probability that an arrival finds the server idle is exactly `1 - rho`. It is the sharpest single check that the queue is work-conserving FCFS with service `size / rate` and nothing else | 0.24747 against `1 - rho` = 0.24714 | 0.24948 against 0.24896 |
| coefficient of variation of the interarrival series | 1 for an exponential; a value off 1 would mean the arrival process is not the Poisson one P-K assumes | 0.99974 +- 0.00119 | 0.99954 +- 0.00122 |
| lag-1 autocorrelation of the interarrival series | 0 for independent draws; this is where a seed lattice or a generator with structure would show | -0.00174 +- 0.00099 | +0.00158 +- 0.00102 |
| coefficient of variation of the packet-size series | 1 for the geometric (`sqrt(1-p)/1 ~ 1` at `p = 1e-3`) | 1.00038 +- 0.00126 | 0.99768 +- 0.00117 |
| lag-1 autocorrelation of the packet-size series | 0 for independent draws | +0.00030 +- 0.00123 | -0.00276 +- 0.00131 |
| per-run mean sojourn time against P-K evaluated at **that run's own** realised `lambda`, `E[S]` and `E[S^2]` | removes the run-to-run variation in the realised load, which is what makes the raw per-run spread 6 %, and asks whether what is left is the queue behaving | -0.628 % +- 0.593 % | +0.079 % +- 0.573 % |

The pairing that the second and seventh rows need - the k-th drawn size with the k-th measured
delay - is legitimate exactly because the queue is FCFS and lossless, and it is confirmed by the
smallest delay in each run being equal to the smallest service time. One detail of our side had to
be allowed for: our kernel's clock is an integer number of picoseconds and the reference's is a
double, so our delay is the service time rounded to the picosecond PLUS the 1 ps stream delay. The
identity check therefore needs a 3 ps tolerance on our side and none at all on theirs. With a
tolerance of 1 ps our fraction reads 0.134 instead of 0.247 - a measuring artefact that looked
exactly like a broken queue for as long as it took to notice the grid.

### What the case rules out, and what it does not

Three things this case settled, and one it did not.

**It found no disagreement between the two simulators, and that is a result with a number on it.**
Every one of the five captured comparisons agrees, and so does the sixth against theory. What makes
the agreement worth something here is that the third side is exact: both simulators sit within a
fraction of a per cent of a closed form that neither of them was fitted to, on a quantity - the
mean sojourn time of a queue at 75 % load - that is sensitive to everything in the model. A
disagreement in the service discipline, the rounding of the packet size, the arrival process or the
order of events at a service completion would all have shown up here, because the formula does not
forgive any of them.

**The per-run variances of the two sides match as closely as their means.** That is a stronger
statement than the means agreeing: the sd of the per-run mean sojourn time is 6.52 % on our side and
6.82 % on theirs, and the other four agree to within 0.15 percentage points. Two simulators can
produce the same mean from differently shaped processes; these two produce the same mean AND the
same estimator variance, which is what you would expect if they are running the same stochastic
process and not merely landing on the same average.

**P-V1: our packet streams carry a `delay` attribute and the reference's do not.** Written up as a
numbered issue in sim/docs/process.md. This was found by generating the model code of an installed
node model and reading the attribute set of its streams: there is no delay there, and a delay on
the reference side belongs to the sending call. Our delay exists because the conservative parallel
kernel needs a positive lookahead on a stream whose endpoints are in different partitions, which is
a partitioning device and not a model parameter - and this case had it set to 1 ms, which was
0.23 % of the compared sojourn time with no counterpart on the other side at all. It is now 1 ps,
the smallest positive value the kernel's time type holds, and it is still carried explicitly in the
closed form so that it cannot hide inside a band.

**What it did not settle.** Our mean packet size is 0.208 % above the closed form, 2.1 standard
errors at sixty runs, and the reference's is 0.111 % below it, 0.8 standard errors, so theirs is the one consistent with theory and the two differ by 0.319 % +- 0.165 %. Two things were done about that rather
than nothing. First, it was checked directly where it could be: 80 million draws of
`ceil(exponential(1024))` through our own generator, four streams of twenty million, give
+0.0070 %, +0.0476 %, -0.0060 % and +0.0005 % against the closed form E[ceil(X)] = 1024.5000813802071, each with a standard error of 0.0223 % - so a bias in the sampler is excluded at the 0.011 % level and the 0.208 % is the
estimator's noise, not the generator's. Second, the shape of the drawn series was measured on both
sides (next subsection) and the two are indistinguishable. Sixty runs of 1800 s resolve this
statistic to 0.10 %, so settling a 0.2 % question needs either four times the replications or a
different experiment - a direct test of the sampler, which is the one that was actually run. The
honest statement is that the case bounds the difference between the two sources' size distributions
at about 0.3 % and does not resolve anything finer.

---

## 21. What a vector carries at its two ends (measured 2026-12-12)

Three separate issues had each found one row too many on the reference side and none of them could
say why: `eth-switched-lan` saw one `Undefined` row at `t = 0` in five of its six vectors
(**E-V8**, `sim/docs/ethernet.md`), `ptp-link-throughput-delay` read 20000 samples against the
reference's 20002 (**N-V1**, `sim/docs/netmodel.md`), and the first explanation offered for the
second one - that the instant `t = duration` carries the `Vector end` terminator and so cannot also
carry a sample - was disproved by the first and withdrawn. They are one question, it affects every
statistic this project registers in every module, and this section settles it by measurement.

Everything here is from `-vector_data` SERIES exports with `capture mode "normal"`, read block by
block: the summary form cannot answer the question because it reports one row per statistic. The
capture scripts are `~/netlab-oracles/opnet/ema/ev8-batch-a.sh` and the probe-list program
`nlev8.em.c` beside it; the prediction this section was judged against was written down first, in
`~/netlab-oracles/opnet/ema/ev8-predictions-2026-12-12.md`, before the batch was submitted.

### The rule

> **Every vector of a statistic attached to an OBJECT - a module's local statistic, or a link
> channel's kernel statistic - opens with exactly one row at `t = 0`, carrying the statistic's
> value at that instant or the word `Undefined` when it has none; a GLOBAL statistic's vector has
> no opening row. Rows at `t = duration` are a different matter entirely: they appear only where
> the owning model writes at that instant.**

Two corollaries, both measured below:

* the opening row is written whether or not the writer ever writes again. A statistic that is
  registered and never written is a vector of exactly **two** rows - `0  Undefined` and the
  terminator - and a summary export of the same vector is a row with every column empty, which is
  the third of the three "never written" shapes section 12 lists. So that shape does *not* mean the
  vector is empty; it means the vector holds nothing but its opening row.
* a reference vector of `n` real samples is `n + 2` declared elements for an object-attached
  statistic (opening row + terminator) and `n + 1` for a global one (terminator only). Neither
  extra row is a sample, and the series parser in `opnet_export.cpp` already counts both
  separately - but its comment attributed the `Undefined` row to "a bucket that received no data",
  which is true of a *bucketed* vector and is not what these rows are.

### The axis, moved with nothing else moving

The decisive control is a single statistic collected twice in one run of
`NLPTP-link1` (seed 1415, `-duration 100.005`): `Traffic Sink.End-to-End Delay (seconds)` as a
local probe on `net.r1.sink` and as a global probe, same model, same module, same converter
invocation.

| vector | declared elements | first row | real samples |
|---|---|---|---|
| `net.r1.sink.Traffic Sink.End-to-End Delay (seconds)` | 10002 | `0  Undefined` | 10000 |
| `Traffic Sink.End-to-End Delay (seconds)` (global) | 10001 | `0.013  0.003` | 10000 |

Confirmed again on a 6.0005 s run of `NLSW-lan4` (seed 1), where the global `Ethernet.Delay (sec)`
vector is exactly the union of the four stations' local ones: 402 declared elements = 401 samples +
terminator, and 401 = 100 + 101 + 100 + 100, the four local vectors' sample counts. The local ones
each open with `0  Undefined`; the global one does not.

### The table

Every row below is a series export read on 2026-12-12. "kind" is what the statistic is, not how it
is reduced.

| statistic | attachment | kind | row at `t = 0` | rows at `t = duration` |
|---|---|---|---|---|
| `Ethernet.Delay (sec)` | global | per-packet value | none | none |
| `Traffic Sink.End-to-End Delay (seconds)` | global | per-packet value | none | none |
| `lan.s0.mac.Ethernet.Load (bits/sec)` | local | rate | 1, `Undefined` | 2, both 0 |
| `lan.s0.mac.Ethernet.Traffic Received (bits/sec)` | local | rate | 1, `Undefined` | 2, both 0 |
| `lan.s0.mac.Ethernet.Delay (sec)` | local | per-packet value | 1, `Undefined` | **none** |
| `lan.sw.mac_1.Ethernet.Load (bits/sec)` | local | rate | 1, `Undefined`, then a real pair | 2, both 0 |
| `lan.sw.eth_switch.Bridge.Traffic Forwarded (bits/sec)` | local | rate | 1, `Undefined` | none |
| `lan.sw.eth_switch.Bridge.Traffic Received (bits/sec)` | local | rate | 1, `Undefined` | none |
| `lan.sw.eth_switch.Bridge.Traffic Filtered (packets)` | local | counter, never written | 1, `Undefined`, and nothing else | none |
| `lan.s0.mac.Ethernet.Collision Count` | local | counter, never written | 1, `Undefined`, and nothing else | none |
| `net.s1.gen.Generator.Traffic Sent (packets/sec)` | local | rate | 1, `Undefined` | none |
| `net.s1.sink.Traffic Sink.Traffic Received (packets/sec)` | local | rate, never written | 1, `Undefined`, and nothing else | none |
| `net.l1 [0].point-to-point.throughput (bits/sec) -->` | link channel (kernel) | rate | 1, value **0** | none |
| `net.l1 [0].point-to-point.throughput (bits/sec) <--` | link channel (kernel) | rate, never written | 1, value **0**, and nothing else | none |
| `net.l1 [0].point-to-point.utilization -->` | link channel (kernel) | level | 1, value **0** | none |
| `net.l1 [0].point-to-point.queuing delay (sec) -->` | link channel (kernel) | per-packet value | 1, **`Undefined`** | none |
| `lan.link0 [0].point-to-point.utilization -->` | link channel (kernel) | level | 1, value **0** | none |
| `lan.link0 [0].point-to-point.queuing delay (sec) -->` | link channel (kernel) | per-packet value | 1, **`Undefined`** | none |

### The prediction, and the one it got wrong

Seven predictions were written down before the confirming batch ran. Five held, one was
untestable (the reference registers no global `Bridge.*` statistic and no `queue size` statistic on
a point-to-point link channel at all - every candidate spelling is refused by name), and **one was
wrong in the way that made the rule a rule**:

* held: `Ethernet.Delay (sec)` local on a station MAC opens `Undefined` and has **nothing** at
  `t = duration` - so the endsim flush of `sim/docs/ethernet.md` E-V8/E-V9 belongs to the MAC's two
  rate groups and not to the module, which is what that fix assumed and nothing had checked;
* held: `Bridge.Traffic Received (bits/sec)` opens `Undefined`, nothing at `t = duration`;
* held: `Bridge.Traffic Filtered (packets)`, never written in this topology, is exactly the two
  rows `0  Undefined` and the terminator;
* held: a link channel's `utilization` opens with a **0**, not with `Undefined`;
* **wrong**: the prediction said a link channel's `queuing delay (sec)` would also open with a 0,
  on the reasoning "kernel statistic, therefore initialised". It opens with `Undefined`. So the
  opening row's value is not decided by who owns the statistic; it is the statistic's value at
  `t = 0`, and an idle link has a defined throughput and utilization (zero) and no defined queuing
  delay. The rule above is the corrected one and the first draft of it was too simple.

### What this means for us

1. **One row, not two, is missing from our link throughput series.** N-V1 recorded 20000 against
   20002 and called both missing rows samples. The terminator is not a sample, so the deficit is
   the single opening row of value 0 at `t = 0`.
2. **Every statistic we register needs an opening row**, with the value rule above, if a series of
   ours is ever to be compared row for row with a series of theirs. Nothing compares `count` or
   `mean` of a series across the two sides today precisely because of this, which is why no
   shipped verdict moves when it is fixed.
3. **No compared number changes either way**, because every measurement window is half-open at the
   top and starts at a warm-up above 0, so neither the opening row nor anything at `t = duration`
   is inside one. `last` and `time-average` are the reductions that would see them, and no shipped
   case uses either on a statistic with a flush.

### A clipped summary export's lower boundary, and the terminator

Re-capturing `eth-coax-collisions` (section 6) gave the first chance to reconcile a window-clipped
SUMMARY export against the unclipped SERIES of the same run, statistic by statistic. On seed 1,
all ten of its keys:

* `Max Time` is exactly the run's `-duration`, and it is the **terminator's** own instant - the
  coax MAC writes nothing at `t = duration` (the ethernet MAC's flush is measurably not on it). So
  the row's `Max Time == duration` test that `header_value()` uses to detect the terminator is
  detecting the terminator and not a real last sample;
* `# elements - 1` equals the number of rows the clip really kept, for all ten;
* `Sample Mean x (# elements - 1)` equals the sum of those rows **exactly**, for all ten. The
  correction in `opnet_export.cpp` is therefore confirmed by measurement and not only by reasoning;
* `-vector_min_time` keeps exactly **one** row at the instant it reports as `Min Time`, which is
  the instant of the last sample at or before the bound. Where several rows share that instant -
  the impulse pair of a rate statistic - the other rows of the pair are dropped. That is why a
  naive "every series row with `Min Time <= t <= Max Time`" recount comes out one row high on the
  two `Traffic Received (bits/sec)` keys and right on the other eight.

---

## 22. What every statistic writes at the start of a run: the E-V8 family, implemented (2026-12-12)

(Section 21 is the measuring pass this section implements: it was written up by a branch running
beside this one and landed first, so the two sections are the measurement and then the
implementation, in that order.)

The E-V8 family is the set of differences between the two sides' series that are not about the
model at all: what a statistic's vector carries at the very **start** and the very **end** of a run,
outside the half-open measurement window `[warmup, duration)` that section 1 defines and that
therefore excludes both instants. Issue **E-V8** in `sim/docs/ethernet.md` named the end-of-run half
in 2026-12-10 and fixed it; **N-V1** in `sim/docs/netmodel.md` named the start-of-run half and
deliberately did not fix it, because fixing it from one capture would have been a guess at a rule.
This section is the rule, measured, and the implementation it got.

### The rule

> Every statistic attached to an **object** - a module's own local statistic, or a link or channel
> statistic the kernel maintains - opens its vector with **exactly one row at `t = 0`**, carrying
> the value the statistic has at that instant, or the word `Undefined` when it has none. A
> **global** statistic's vector has **no** opening row. Rows at `t = duration` are not part of this
> rule: they appear only where the owning model writes at that instant.

Two corollaries, both measured:

* the opening row is written whether or not the writer ever writes again, so a statistic that is
  registered and never written is a vector of exactly that row (plus the converter's `Vector end`
  terminator on the reference side, which we do not have);
* neither the opening row nor the terminator is a sample, so a reference vector of `n` real samples
  declares `n + 2` elements for an object-attached statistic and `n + 1` for a global one.

The opening row's value is decided by **whether the statistic has a value with nothing having
happened yet**, not by who owns it. An idle link has a defined throughput and a defined utilization
(both 0) and no defined queuing delay (`Undefined`), and all three were measured on the same link
channel in the same run. That is the part of the rule that was got wrong first and corrected by a
written prediction failing: the prediction that `point-to-point.queuing delay (sec)` would open
with 0 "because it is a kernel statistic" was recorded, dated and then falsified.

### The evidence, and a second measurement made for this section

The measuring pass is written up in the predictions file kept with the reference tooling outside
this repository (`ev8-predictions-2026-12-12.md`): 18 vectors tabulated, one axis moved at a time,
five predictions held, two untestable, one wrong. Its decisive control is
`Traffic Sink.End-to-End Delay (seconds)` collected **locally and globally in one run** of
`NLPTP-link1` seed 1415 - same model, same module, same converter invocation - which is 10002
elements opening `0 Undefined` against 10001 opening with the first real sample.

Before implementing it, the rule was checked **again, independently and over every series export
this project has ever staged**, which costs no VM call at all: 840 vectors across eight cases
(`eth-coax-bus-csmacd`, `eth-switched-lan`, `ip-forward-chain`, `mm1-queue`,
`ptp-link-throughput-delay`, `rip-convergence`, `tcp-transfer`, `udp-app-throughput`), every one of
them a `-vector_data` export with its declared `Number of values`:

| | vectors | open with a row at `t = 0` | opening value |
|---|---|---|---|
| attached to an object | 740 | **740** | 710 `Undefined`, 30 the number `0` |
| global | 100 | **0** | - |

and in all 840, `Number of values` equals opening row + samples + `Undefined` buckets + terminator,
with nothing left over. The 30 that open with `0` rather than `Undefined` are exactly the kernel
link-channel statistics: `net.l1 [0].point-to-point.throughput (bits/sec) -->`,
`...throughput (packets/sec) -->` and `...utilization -->` over the ten seeds of
`ptp-link-throughput-delay`. Everything else in the scan - counters, rates, levels and per-packet
values alike, from `Ethernet.Load (bits/sec)` to `TCP Connection.Congestion Window Size (bytes)` -
is a statistic a model writes, and every one of them opens `Undefined`. Not one vector contradicts
the rule or the element arithmetic. The scan is a few lines of Python over
`~/netlab-oracles/opnet/ema/refroot/*/staging/*.txt`
(`~/netlab-oracles/opnet/ema/ev8-scan-staged-vectors.py`, with its output beside it as
`ev8-scan-2026-12-12.txt`); it is not in this repository, because neither is the staging tree it
reads.

### What was implemented, and where the rule lives

`netlab::results::SeriesBounds` (`sim/modules/results/include/netlab/results/series_bounds.hpp`)
carries the rule, and `write_series` is the one place either statistic system in this tree writes a
bound row. The rule is attached to the **registration**, not to the writer, so a module that
registers a statistic cannot get it wrong by forgetting it in its model code:

| registration | bounds | opening row |
|---|---|---|
| `op_stat_reg` / `op_stat_obj_reg`, `OPC_STAT_LOCAL` | `attached_undefined()` | `t = 0`, no value |
| `op_stat_reg`, `OPC_STAT_GLOBAL` | `global()` | none |
| `netmodel::ModuleSetup::stat` (a behaviour's own statistic) | `attached_undefined()` | `t = 0`, no value |
| link / channel statistic, `TimeAverage` or `SumPerTime` | `attached_value(0.0)` | `t = 0`, value 0 |
| link / channel statistic, `Sample` | `attached_undefined()` | `t = 0`, no value |

"No value" is a quiet NaN in our vectors (`results::kNoValue`), which is the IEEE spelling of the
word the reference's converter prints. It is **not a sample** anywhere: it is not in
`StatRec::samples` or `Statistic::samples()`, `op_stat_read` does not see it, no statwire fires for
it, it contributes to no scalar and no time average, and `validate::reduce` drops every no-value
row before reducing - on both sides, so the two are reduced by the same arithmetic over the same
rows. An **infinity** is not a no-value row: it is a value, a wrong one, and it is reduced, so that
it reaches `summarize`, which refuses a non-finite per-seed number by name rather than letting a
silent 0 stand in for a loud error. A statistic nothing ever wrote still gets **no scalar**, which is what the reference's own
summary export of one shows: every numeric column, element count included, empty.

Every reader in the tree learnt the same distinction in the same change, because a row of no-values
shown as a sample is a different lie in each of them:

| reader | before | after |
|---|---|---|
| `results::VectorSummary` | `count=1`, `min`/`max`/`mean`/`sd` all NaN | `count=1 no_value=1`, the four numbers over the rows that carry a value |
| `results_dump` | `n=1 min=nan max=nan mean=nan sd=nan` | `n=1 (1 without a value) min=0 max=0 ...`, and a `no_value` field in its JSON |
| `netlab-validate run-stats` | `10000 samples` | `10001 rows` - the reductions beside it are still over the samples |
| the run review's plot | ", 1 sample(s) not finite and not drawn" | ", 1 row(s) carry no value", with "not finite" kept for the rows a model really did break |
| the run review's list | a `Samples` column counting rows | a `Rows` column, which is what it was always counting |

The run review's five numbers come from `validate::reduce`, so they were already right the moment
`reduce` was; what changed there is only what the interface SAYS, and a series of nothing but
no-value rows now reads "no sample: every row carries no value" rather than "no finite sample to
draw", because a registered-but-never-written statistic is not a damaged file.

The end-of-run half of the mechanism (`SeriesBounds::closing`) exists and is tested and is **off
everywhere**. No measurement settles an end-of-run row for any statistic kind, and the one model
that writes at that instant - the non-coax Ethernet MAC's two rate groups - does it from its own
model code, per rate group rather than per module (`lan.s0.mac.Ethernet.Delay (sec)`, a statistic of
the very module that flushes, has nothing at `t = duration` while the same module's Load and
Traffic Received rates have two rows each).

### What is switched on, what is left off, and what would settle the rest

Switched on, each backed by a measurement of a statistic of that shape: a model's **counter**, a
model's **rate**, a model's **level** (`TCP Connection.Congestion Window Size (bytes)` in the scan),
a model's **per-packet value**, a model statistic the model **never writes**, a kernel link or
channel **level**, a kernel **rate** and a kernel **per-observation value** - and, on the other
axis, every **global** statistic, which opens with nothing.

Left off, with what would settle each:

1. **Any row at `t = duration`** (`SeriesBounds::closing`), for every kind. The measurement says
   rows at that instant are not part of this rule and come only from a model writing there. What
   would settle one for a kind is a reference export of a statistic of that kind whose owning model
   writes nothing at the end and which nevertheless has a row at `duration` - the Ethernet MAC's
   rate groups are the only writers found in this installation, and they are already reproduced in
   model code.
2. **An object statistic (`op_stat_obj_reg`) registered with `OPC_STAT_GLOBAL`.** Treated as global
   (no opening row), because scope is the axis the measurement moved. No reference vector of this
   shape was exported; the MPLS LSP statistics are the only object statistics in this tree and they
   are all local. A probe on a globally scoped object statistic in an EMA scenario would settle it.
3. **A statistic registered after the run has started** (a process created mid-run). Ours puts the
   opening row at the run's start whatever the registration instant, because the row is a property
   of the series. The reference's behaviour here is not measured; a scenario whose process creates
   a child at `t > 0` that registers a statistic would settle it, and the answer only matters for
   the row's INSTANT, not for whether it exists.
4. **`netmodel::behaviours`' own statistics on the value axis.** They are model-written, so they
   open with no value, which is what every model statistic in the 840-vector scan does - but none
   of those behaviours corresponds to an installed model, so there is nothing to compare one
   against name for name. The attachment axis is settled; the value axis is settled only by
   analogy with every other model statistic.

### No compared number moves, and that is measured rather than argued

Every window this harness uses is `[warmup, duration)` with `warmup > 0` in all eleven cases (the
smallest is `tcp-transfer`'s 0.5 s), so a row at `t = 0` is below every window. Two measurements
rather than one argument:

* `netlab-validate run-stats ptp-link-throughput-delay --seed 1415` on the build before the change
  and on the build after it differs in **exactly six lines, each a row count rising by one, and in
  no value**. Every reduction the tool prints for all six statistics - `mean`, `sum-per-time`,
  `time-average`, `sum`, `count`, `max` - is byte-identical, including the link rate's 500,
  100 000, 9e6 and 18 000, which are the numbers the reference capture agrees with;
* the whole harness was run on both builds - the ten-case suite with `--require-pass 139` and the
  `eth-coax-collisions` gate - and not merely the summary lines but the **whole report is
  byte-identical**: the same md5 for `suite.txt` and for the `--ci` file, and a sorted diff of the
  two `--json` reports is empty. `summary: 139 pass, 0 fail, 0 inconclusive, 0 without reference,
  0 error` / `verdict: PASS` on both, every one of the ten cases `[PASS]` on both, and the
  `eth-coax-collisions` gate still printing exactly the line its CMake test demands,
  `summary: 6 pass, 0 fail, 4 inconclusive, 0 without reference, 0 error`.

An extra row at the start must not depend on the thread count or the partitioning, which it cannot:
it is a constant of the registration rather than something the event loop produces. That is
nevertheless measured both ways - the two new `[series_bounds][determinism]` tests compare whole run
directories across 1/2/4 partitions and 1/2/4 threads, and the harness's own
`netlab-validate determinism ip-forward-chain` reports **identical numbers over 7 effective
configurations** (1p/1t, 1p/2t, 2p/1t, 2p/2t, 2p/4t, 4p/4t, 4p/8t) on the build with the row in it.

The one reduction that could have moved without the `reduce` change is `time-average`: with a
warm-up above zero the opening row sits just *before* the window, which is exactly where the time
average reads the level the signal starts at, and a no-value row left in would have turned the whole
integral into a NaN. `test_stats.cpp` has that case, and it is there because a test that only
counted rows would have passed while that integral was broken.

### Row counts after the change

For a statistic with `n` real samples our vector now holds `n + 1` rows when it is object-attached
and `n` when it is global, against the reference's `n + 2` and `n + 1`; the remaining row is the
converter's `Vector end` terminator, which is a property of the reference's export route and not of
a statistic. MEASURED on this machine, `ptp-link-throughput-delay` seed 1415, development build
(unoptimised, ASan + UBSan):

| statistic | our rows before | after | reference's declared elements | of which real samples |
|---|---|---|---|---|
| `l1 \| point-to-point.throughput (bits/sec) -->` | 20000 | **20001** | 20002 | 20000 |
| `l1 \| point-to-point.throughput (packets/sec) -->` | 20000 | **20001** | 20002 | 20000 |
| `l1 \| point-to-point.utilization -->` | 20000 | **20001** | 20002 | 20000 |
| `r1.sink \| Traffic Sink.End-to-End Delay (seconds)` | 10000 | **10001** | 10002 | 10000 |
| `r1.sink \| Traffic Sink.Traffic Received (packets/sec)` | 10000 | **10001** | 20002 | 20000 |
| `s1.src \| Traffic Source.Traffic Sent (packets/sec)` | 10000 | **10001** | - | - |

(Our figures come from `run-stats` on the two builds. The reference's declared column is the
export's own `Number of values` for the staged seed-1415 capture; the samples column is that count
less the opening row and the terminator - which is where the three link statistics need care,
because their opening row carries the number 0 and so is not marked `Undefined` anywhere in the
file. It is still not a sample: counted as one, their series would hold 20001 samples for 10000
packets written twice each. The last row has no counterpart on the reference side, because that
scenario's generator is a different model with a different statistic name.)

So the whole of N-V1's "two rows still missing" is accounted for: one was a sample and is now
written, one is a terminator and is not a sample. `netlab-validate run-stats` now says **rows**
rather than "samples" in that column, because the two are no longer the same number.

**What it costs a run directory**, measured on `ip-forward-chain` seed 1, the same development
build: 48 files and 4 064 208 bytes before, **176 files and 4 134 544 bytes** after - the extra 128
files are the registered-but-never-written statistics of the five nodes' IP, generator and sink
modules, each one vector of a single row, and the whole directory grows by 1.7 %. A statistic that
is registered and never written now leaves a trace, which is the point: its absence used to be
indistinguishable from "this statistic does not exist in our model at all", and that distinction is
exactly what the `Bridge.Traffic Filtered (packets)` investigation in section 6 needed two reference
exports to establish.

**One row count in that table still disagrees, and it is not this family.** The sink's
`Traffic Received (packets/sec)` is 20000 samples on the reference side and 10000 on ours, because
the installed sink writes the *pair* `v` then `0.0` into a per-second statistic and `netmodel`'s own
`Sink` behaviour writes one sample. That is the same shape difference as E-V5/E-V7 on the Ethernet
side, in a different model, and `sim/docs/process.md` section 7 records that the process module's
sink does reproduce the pair - so it is `netmodel::behaviours::Sink` that does not. It is inert for
`sum` and `sum-per-time` (the extra row is a zero) and this case compares neither `count` nor `mean`
of it, so nothing here turns on it; it is written down because the table above would otherwise look
like this change had left a row missing.

## 23. Every shared format declared the same way (measured 2026-12-17)

A fidelity check that needed no run of the reference and no statistic: the field lists the modules
declare, compared against each other.

A format is found by name. Several modules of one stack declare the same one — a transport and the
network layer both declare the ICIs between them, because neither may depend on the other — and
each of them yielded to whatever was registered first *without looking at it*. Where two
declarations disagreed, the module that registered second wrote fields the registered format did
not have, `set_*` returned an error the call site discarded, and the reader read a field that had
never been set. Nothing in the suite noticed, because nothing in the suite compared the
declarations.

**How it was measured.** `sim/modules/validate/tests/test_format_agreement.cpp` registers each
module's formats into a registry of its own, reduces every format to the fields, kinds and widths
in declaration order, and compares every name that more than one module declares. On the
development build at `cd1afc05`: **21 names are declared by more than one module; 12 agreed and 9
did not.**

**What the 9 were.**

| format | modules | the disagreement |
|---|---|---|
| `inet_encap_req` | `tcp` vs `udp` | 6 fields with 32-bit unsigned addresses and a non-reference `protocol`, vs the reference's 13 with addresses as canonical text |
| `inet_encap_ind` | `tcp` vs `udp` | 6 fields vs the reference's 13 |
| `ip_encap_req_v4` | `ip`, `multicast` vs `udp` | no `RSVP Packet Route Info`, 64-bit addresses, `DF` appended, vs the reference's list |
| `ip_encap_ind_v4` | `ip`, `multicast` vs `udp` | `dest_addr` in a different position, differing widths |
| `ip_arp_req_v4` | `arp` vs `ip`, `multicast` | address family and an IPv6 address, vs one 64-bit `next_addr` |
| `ip_mac_req` | `arp` vs `ethernet` | `hsrp_info` present vs absent |
| `tpal_req` | `udp` vs `apps` | `RSVP Parameters` and `Want Indication` present vs absent |
| `tpal_ind` | `udp` vs `apps` | differing widths |
| `tpal_serv_reg` | `udp` vs `apps` | `Protocol` first vs last |

The four reference files were read directly (`ip/inet_encap_req.ic.m`, `ip/inet_encap_ind.ic.m`,
`ip/ip_encap_req_v4.ic.m`, `ip/ip_encap_ind_v4.ic.m`) to settle which declaration is faithful. Two
findings came out of that reading. `udp`'s declarations are the reference's, field for field, in
all four cases. And the field *order* of `inet_encap_ind` and `ip_encap_ind_v4` genuinely differs
in the reference — `dest_addr` sits after `congestion_experienced` in the first and after
`Type of Service` in the second — which is why `sim/docs/spec-ip-icmp.md` and
`sim/docs/spec-udp-apps.md` give different orders. Both were right; neither was a transcription
error.

**What was fixed.** The `inet_*` pair, because that one lost a destination address. `tcp` adopted
the reference's thirteen-field declarations; its non-reference `protocol` field, which nothing ever
wrote, is gone; its writers put canonical text in `dest_addr`/`src_addr` and its one address reader
takes either form. Measured after: in both registration orders the registered format has the
reference's 13 fields and an address written by `tcp` is read back by `ip_encap`'s own reader
(192.168.0.1 in, 192.168.0.1 out; before the fix, `set_uint` was refused and the reader returned
nothing). **9 disagreements became 7, and 12 agreements became 14.**

**What holds it.** `FormatRegistry::add_shared` refuses a declaration that differs from one already
registered, naming the first field that disagrees, and `tcp` and `udp` use it for the shared ICIs.
`netlab_format_agreement_tests` pins the remaining 7 by name, and the pin is exact in both
directions: a new disagreement fails it, and so does fixing one without removing its line. The test
was checked by widening one field of `tcp`'s declaration by 32 bits — it failed and printed both
declarations.

**Not fixed, and not claimed.** The other 7. The two `ip_*_v4` ones are the lower risk (an ICI is
never bit-packed, so order costs nothing there, and `DF` is a deliberate addition — but the missing
`RSVP Packet Route Info` is a real gap). `ip_arp_req_v4` and `ip_mac_req` are the concrete form of
"`arp` cannot yet run next to the real `ip`". Each is recorded in its module's document. And
whether BGP can now ride the real `ip` module was **not** measured: the ICI reason for its stub
relay is gone, but the wiring was not done or tested.

> **CORRECTED 2026-12-17.** "The two `ip_*_v4` ones are the lower risk" was wrong, and section 24
> is the measurement that shows it. Ranking them by field *order* missed the field *widths*: `udp`
> declared the indication's addresses at 32 bits, and an IPv4 address written the way
> `ip/src/forwarding.cpp` writes it does not fit a signed 32-bit field. Whenever `udp` registered
> first, both addresses of every indication were dropped. That is the same defect as the `inet_*`
> one, in the pair I had called the safer of the two.

## 24. The `ip_encap` pair, and the width nobody asked for (measured 2026-12-17)

**The claim.** `ip` and `udp` both declare `ip_encap_req_v4` and `ip_encap_ind_v4`. Section 23
found them to disagree and ranked them the lower risk of the four. They are now one declaration,
and the ranking was wrong.

**How it was measured.** The two reference files were read again — `ip/ip_encap_req_v4.ic.m` and
`ip/ip_encap_ind_v4.ic.m`, thirteen attributes each — and a program on the development build
(`bmerged`, Debug, ASan/UBSan) registered the two modules' formats in both orders and made the
exact write `ip/src/forwarding.cpp` makes: an IPv4 address held as a positive `uint32`, widened to
`int64`.

```
before, udp first: src_addr declared 32 bits   set_int(3232235521) -> REFUSED  read back 0 -> 0.0.0.0
before, ip  first: src_addr declared 64 bits   set_int(3232235521) -> ok       read back 192.168.0.1
after,  either:    src_addr declared no width  set_int(3232235521) -> ok       read back 192.168.0.1
```

**What it means.** A declared integer width is range-checked on every write
(`packet/src/record.cpp`), and 192.168.0.1 is 3 232 235 521, which is ≥ 2³¹ and so does not fit a
*signed* 32-bit field. With `udp` registered first, `forwarding.cpp` lost both the source and the
destination address of every indication for any address from 128.0.0.0 up, and the `(void)` on the
call discarded the error. Nothing in the suite saw it, because no suite registers the two modules
in that order.

**What was fixed.** Both declarations are the reference's thirteen attributes in the reference's
order — `RSVP Packet Route Info` sixth in the request, `dest_addr` eighth in the indication, after
`Type of Service` — with `DF` appended to the request and now declared by `udp` too, so the two
agree. Every integer attribute of the two is declared **width-free**, which is what the reference's
own files say: an ICI carries a kind and a default and no width, because an ICI is never
transmitted. `udp` no longer lists the pair among the formats it may not share, so a future drift
is refused rather than absorbed, and `rip` and `case_udp_app_throughput` — which discarded
`register_all`'s status — now abort the run on a conflict instead of continuing with half a format.

**What holds it.** A third case in `netlab_format_agreement_tests` asserts, in both registration
orders, the two field counts (14 and 13), the positions of `RSVP Packet Route Info`,
`Type of Service` and `dest_addr`, that both addresses of the indication are width-free, and that
the forwarding write round-trips. **7 disagreements became 5, and 14 agreements became 16.** The
test was checked by putting `src_addr` back to 64 bits in `ip`: the census case failed and printed
the set difference, and the new case failed at `register_all`, which now reports the conflict.

## 25. `ip_mac_req`: the open item that blamed the wrong module (measured 2026-12-17)

**The claim.** `arp` and `ethernet` both declare `ip_mac_req` and disagree. The open item recorded
it as "`arp` adds `hsrp_info`, which `ethernet` does not declare" — which reads as though `arp` had
added a field of its own. It had not.

**How it was measured.** `strings -n 2 ip/ip_mac_req.ic.m` prints five attributes:

```
dest_addr@integer@-1@
protocol_type@integer@0@
vlan_id@integer@0@
src_mac_addr@integer@-1@
hsrp_info@structure@OPC_NIL@
```

`hsrp_info` is the reference's, so `arp`'s five-attribute declaration is the faithful one and
`ethernet`'s four-attribute declaration was the defect. The open item named the right pair and the
wrong culprit. This is the fourth open item in three waves to be mis-stated about its own defect
(after `atm.md` item 35, `bgp.md`'s third, and section 23's ranking of the `ip_encap` pair). An open
item is a hypothesis, not a finding; the reference file settled all four.

**Why it mattered.** `ethernet` is the lower layer and registers first in an ordinary node, so the
losing order was the usual one, not the rare one. `arp/src/ip_arp_v4.cpp` writes `hsrp_info` on
every `ip_mac_req` it builds. On the development build (`bmerged`, Debug, ASan/UBSan), with the
exact write that file makes:

```
before, ethernet first: fields=4  hsrp_info declared=NO   set_uint -> REFUSED
before, arp      first: fields=5  hsrp_info declared=yes  set_uint -> ok
after,  either:         fields=5  hsrp_info declared=yes  set_uint -> ok
```

**What was fixed.** `ethernet` declares `hsrp_info`, as the same opaque handle `arp` uses. Both
declarations dropped the bit widths from their four plain integer attributes, for the reason
section 24 measured — no loss was measured from the widths on this format, so that part is for the
rule rather than for a bug. **5 disagreements became 4, and 16 agreements became 17.**

**What holds it.** A fourth case in `netlab_format_agreement_tests` asserts, in both registration
orders, that the format has five attributes with `hsrp_info` last and unsigned, that the four
integers are width-free, and that `arp`'s write round-trips. Checked by removing the attribute from
`ethernet` again: the census case failed and named `ip_mac_req`, and the new case failed at the
write. **81 assertions in 4 test cases** after the fix.

**Still open: `ip_arp_req_v4`.** Here `ip` is the faithful one. `ip/ip_arp_req_v4.ic.m` declares
four attributes and `next_addr` is a `structure`, so `ip`'s single handle is the right shape and
`arp`'s three flat attributes (`next_addr_family`, `next_addr_v4`, `next_addr_v6`) are a
decomposition of it. Collapsing them is a design change, not a declaration change — fourteen uses
across five files of `arp`, which would need a handle into an address pool. This is the last of the
four encapsulation/resolution ICIs and the real content of "`arp` cannot yet run next to the real
`ip`". The remaining three pins are the TPAL trio, `udp` versus `apps`.

## 26. The TPAL trio, and an attribute that was never the reference's (measured 2026-12-17)

**The claim.** `udp` and `apps` both declare `tpal_req`, `tpal_ind` and `tpal_serv_reg`. Section 23
recorded the disagreement as "`udp` declares the reference's list, `RSVP Parameters` and
`Want Indication` included; `apps` declares neither". Half of that was wrong, and the other half
understated what it cost.

**What the files say.** `strings -n 1` over `tpal/tpal_req.ic.m`, `tpal/tpal_ind.ic.m` and
`tpal/tpal_serv_reg.ic.m`:

| file | attributes | note |
|---|---|---|
| `tpal_req.ic.m` | 14 | `RSVP Parameters` thirteenth; **no `Want Indication`** |
| `tpal_ind.ic.m` | 8 | the names and order both modules already had |
| `tpal_serv_reg.ic.m` | 5 | `Protocol` **first**, then `Service Name`, `Port`, `Popularity`, `Server Type` |

**`Want Indication` is not the reference's.** `grep -ril 'want.indication'` over the whole
installation finds nothing, and the only "want" anywhere under `tpal/` is an English word in a
comment of `tpal_api.ex.c`. It is `udp`'s own attribute, and `udp/src/formats.cpp` has always said
so in a comment ("Our own field, not one of the reference's fourteen"); the summary row in section 23
and in `sim/docs/udp.md` conflated it with `RSVP Parameters`, which *is* the reference's. The code
was right and the record was not — the fifth time in three waves that a recorded item has been
mis-stated about its own defect.

**What it cost: a changed decision, not a lost value.** This is the first of the five where the
consequence was not a dropped field. `udp/src/api.cpp` writes `Want Indication` as 0 for an
application that asked *not* to be told when its session opens. `udp/src/tpal_intf_udp.cpp` reads
the attribute with a default of **1**. With `apps` registered first the attribute did not exist, so
the write was refused, the read fell back to the default, and the application's "no" silently became
a "yes". Measured on the development build (`bmerged`, Debug, ASan/UBSan):

```
before, apps first: fields=13  RSVP Parameters=NO   Want Indication=NO   set_int(0) -> REFUSED  transport sees want_indication=1
before, udp  first: fields=15  RSVP Parameters=yes  Want Indication=yes  set_int(0) -> ok       transport sees want_indication=0
after,  either:     fields=15  RSVP Parameters=yes  Want Indication=yes  set_int(0) -> ok       transport sees want_indication=0
```

`RSVP Parameters` is written only as nil, and only by `udp`, so losing it cost nothing at run time —
but it is the reference's attribute and `apps` lacking it was still a gap.

**One thing that looked like the section 24 defect and was not.** `tpal_ind`'s
`interface received` was declared at 32 bits by both modules and carries an IPv4 address, which is
exactly the shape that dropped addresses in `ip_encap_ind_v4`. It never lost one:
`InetAddress::to_ipv4_int()` returns `std::int32_t` and `rcvd_iface_v4_` is an `std::int32_t`, so
every write was already sign-correct and in range. `udp` carries IPv4 as a signed `int32` throughout;
`ip/src/forwarding.cpp` used `Ipv4Address::value()`, a `uint32`, which is why one lost addresses and
the other did not. The attribute is width-free now for the rule, not for a bug.

**What was fixed.** `apps` declares all three exactly as `udp` does: the reference's names, kinds and
order, `RSVP Parameters` present, `Protocol` first in `tpal_serv_reg`, `Want Indication` appended to
the request as `udp`'s documented addition, and every integer attribute width-free.
**1 disagreement remains and 20 agree** — `known_to_disagree` is gone from `udp/src/formats.cpp`
altogether, because there is no exception left to list, and every format that module declares now
goes through `add_shared`.

**What holds it.** A fifth case in `netlab_format_agreement_tests` asserts, in both registration
orders, the three field counts (15, 8 and 5), the positions of `RSVP Parameters`,
`Application Type`, `Want Indication`, `interface received`, `Protocol` and `Server Type`, and that
a written 0 for `Want Indication` reads back as 0. **110 assertions in 5 test cases.** Checked by
removing `Want Indication` from `apps` again: the census case failed and named `tpal_req`, the new
case failed, and `udp::formats::register_all` returned the conflict instead of yielding.

**What is left.** `ip_arp_req_v4`, the one remaining pin, where `ip` is the faithful one and `arp`'s
three flat address attributes are a decomposition of the reference's single `structure`. That is a
design change, not a declaration change — see `sim/docs/arp.md`.

## 27. `ip_arp_req_v4`: the last disagreement, and a handoff that never happened (measured 2026-12-17)

**The claim.** `ip` and `arp` both declare `ip_arp_req_v4`. Section 25 recorded that "`ip` is the
faithful one" and that collapsing `arp`'s three address attributes into one was a design change
beyond a declaration fix. **The direction was wrong**, and the cost was larger than recorded.

**Where the answer came from.** Not from the ICI file, which only says `next_addr@structure@@`, but
from the reference's own code — which is what settled it. `ip/ip_arp_v4.pr.c`:

- `WAIT --[IP_ARRIVAL]--> WAIT / IP_PACKET_HANDLE`, where `IP_PACKET_HANDLE` is
  `arp_packet_from_ip_handle (intrpt_strm)`;
- that function takes the attribute with `op_ici_attr_get_ptr (iciptr, "next_addr",
  (void**) &inet_next_addr_ptr)`, fatal if absent;
- then reads `inet_address_family_get (inet_next_addr_ptr)`, hands a v6 next hop to the IPv6
  neighbour-discovery child, and otherwise takes `inet_ipv4_address_get (*inet_next_addr_ptr)`.

`include/ip_addr_v4.h` gives the structure: `unsigned char addr_family` plus a union of an IPv4
address or a **pointer** to an IPv6 one, with `InetT_Addr_Family` a plain enum — `v4 = 0`, `v6 = 1`,
`Invalid = 2`, `Unknown = 3`.

So the three pieces the reference reads are family, v6 address, v4 address: exactly what `arp`
declares. **`arp`'s declaration was the complete one and `ip`'s single integer carried neither the
family nor an IPv6 address.** Carrying the IPv6 address inline rather than behind a pointer is not a
shortfall but the correct reimplementation under `sim/CONTRACT.md`, and
`sim/docs/spec-ethernet-arp.md` section 13.8 had recorded that deviation from the start. The
specification was right; the open item was not. **Sixth of six** — and the first written by this
session rather than inherited.

**What it cost.** The one name both declared, `next_addr`, had a different *kind* on each side —
`uint_` in `arp`, `int_` in `ip` — so neither could read what the other wrote, in either order:

```
before, ip  first: fields=4  ip's set_int("next_addr") -> ok        arp reads family=MISSING v4=MISSING
before, arp first: fields=6  ip's set_int("next_addr") -> REFUSED   arp reads family=ok      v4=ok (nothing written)
after,  either:    fields=6  ip writes family -> ok, addr -> ok     arp reads family=4       v4=192.168.0.1
```

Both orders ended at `fatal("the ip ICI carries no next-hop address")` in `arp/src/ip_arp_v4.cpp`.
This is the whole content of "`arp` cannot run next to the real `ip` module": not a lost attribute
but a handoff that could not happen at all. It is also the only one of the six where the two
declarations shared a name and disagreed on its *kind* rather than on which names existed.

**What was fixed.** `ip` declares the same six attributes and writes `next_addr family` and
`next_addr` at both of its `ip_arp_req_v4` sites. It is IPv4-only, so the family is always v4 and
`next_addr v6` stays unset. `multicast` needed no change; it calls `ip::register_formats`. The family
values stay 4 and 6 rather than the reference's 0 and 1 — the value never leaves memory and
spec-ethernet-arp.md 13.8 chose the mnemonic pair deliberately, but the reference's numbering is now
recorded so that nobody reads ours as a match.

**Zero disagreements.** `known_disagreements()` in `netlab_format_agreement_tests` is now empty.
**All 21 format names declared by more than one module agree, field for field.** Of the nine the
census found on 2026-12-17, all nine are closed, in five pull requests.

**A 1:1 check the same reading made possible.** The reference's `WAIT` state carries five
self-transitions — `IP_ARRIVAL / IP_PACKET_HANDLE` (`tr_9`), `DLL_ARRIVAL / MAC_PACKET_HANDLE`
(`tr_10`), `TIMER_EXP / ARP_TIMER_HANDLE` (`tr_11`), `NODE_FAILREC / IPv6_ND_INVOKE` (`tr_6`) and
`UNKNOWN_PACKET / DROP_PACKET` (`tr_12`). `sim/modules/arp/src/ip_arp_v4.cpp` declares the same
five, with the same condition and executive names and the same transition labels, in the same order.

**What holds it.** A sixth case in `netlab_format_agreement_tests` asserts, in both registration
orders, the six attributes with their kinds in order, and that the handoff round-trips: family 4 in
and 4 out, 192.168.0.1 in and out, `next_addr v6` unset. **145 assertions in 6 test cases.** Checked
by putting `ip`'s `next_addr` back to `int_(..., 64)`: the census case named `ip_arp_req_v4` and the
new case failed.

---

## 28. `state_vars` and `temp_vars` stop carrying the reference's declarations (2026-12-17)

Opening `ip_arp_v4` in the reference's own process editor and pressing **F4** shows its
state-variable table: twenty-eight entries, beginning `Objid my_id`, `Objid my_node_id`,
`char proc_model_name [32]`. Our `FsmDef::state_vars` for the same model held nine, three of which
(`mac_ici`, `local_intf`, `arp_cache`) were neither the reference's spelling nor ours.

A census of every model compiled into this build measured the gap. Eight of our models name a
process model the reference also has; **all eight differed**, and twenty-one lists across ten
modules named types that **do not exist anywhere in this repository**: `IpT_Interface_Info`,
`OspfT_Interface`, `IsisT_System`, `EigrpT_AS_Params`, `BgpT_Conn_Info`, `RipT_Process_Params`,
`ArpT_Vlan_Table_Entry`, `MplsT_Label_Space`, `OmsT_Qm_Info`, `TpalT_Port`,
`EthT_Frame_Bursting_Status`. Each occurred in exactly one place — the string list itself. They
documented the reference's structures, not ours.

### Which way to close it

The obvious reading is "make them faithful", and it is the wrong one.
`sim/docs/framerelay.md` section 7 had already raised the question from the other side: four
overlapping 8-grams in the clean-room self-check fell inside `fr_switch`'s `state_vars` list,
"the one place in the diff where a reference *declaration* rather than a *fact* is reproduced,
and whoever owns that convention should decide whether it stays."

`sim/CONTRACT.md` settles it. The facts that may be taken from the installation are enumerated
there — state names, transitions, attributes, defaults, statistic names, packet field layouts,
pipeline-stage ordering — and a declaration is not one of them. A state-variable block is C, in
the reference's own header types and identifiers. Making the lists *more* faithful would have
moved this repository toward the clean-room line, not away from it.

So the lists now describe what our own classes hold, in our names and types. `ip_arp_v4` went from
nine entries to the twenty-four members `IpArpV4` declares. **All 38 `state_vars` lists changed, in
fifteen modules**, and the 8 `temp_vars` lists with them: `rip_v3`'s six per-invocation values moved
from `state_vars` to `temp_vars` where they belong, and `atm`'s two models gained the `temp_vars`
list they lacked.

The second half of the census was the one that had not been asked. Twenty-one lists named a
reference *type*; **fourteen more named nothing at all** — `list app_records`, `double send_time`,
`int num_rx_busy`, `List tcb_list`, `Stathandle bits, bitssec, pkts, pktssec, delay (local +
global)` — identifiers no class in this repository declares, in modules (`apps`, `ethernet`'s bus
and hub, `framerelay`'s access, `process`'s textbook models, `rtesupport`, `udp`) that the first
pass had passed as clean because they named no reference type either. Forty-seven such entries. A
field that documents a model has to name the model; both halves are now closed by the same rule.

### What it costs, and what it does not

Our process editor's "State variables..." window no longer shows what OPNET's shows for the same
model. That is a deliberate deviation, recorded here and in `sim/docs/model-authoring.md`.

It costs nothing in behaviour. For a model compiled into this build these two fields are
documentation; the state lives in the C++ members either way, and the generator reads them only
for models authored in the interface.

### Verified

- A re-run of the census finds **zero** lists naming a reference type (`[A-Z]\w*T_\w+`, `OpT_*`,
  `Boolean`, `Prohandle`, `OmsT_*`), and **zero** entries, across all 46 lists, naming an
  identifier that is not declared in the owning module's headers or its own translation unit.
  Both checks are mechanical and were run before and after.
- `sim/tools/opnet/cleanroom_scan.py` against the reference's `ip` directory: `arp` falls from
  **31** unaccepted overlapping windows to **26**, and **no** flagged window now lies inside a
  `state_vars` or `temp_vars` range (the lists are at lines 151-167; the flagged lines are 64, 66,
  124-127, 204, 207, 214, 273, 327, 440, 500, 501, 554 — all of them KP-layer call sequences and
  transition names, which are by design). Against `frelay`, `fr_switch`'s list is at lines 84-91
  and no flagged line falls in it; section 7's four 8-grams are gone.
- Full `ctest`: 39/39, UI on. The two long suites are included.

## 29. Node models: the reference's device structure becomes machine-readable (2026-12-18)

Every validation case so far has been built by a hand-written builder, because the reference's
node models are binary and no text converter ships with the installation. That made the devices
the one part of the reference nothing could check mechanically: a process model's states could be
read out of its `.pr.c`, but which modules a router contains and how they are wired was read by
eye, once, by whoever wrote the spec.

That is no longer so. The reference's own External Model Access API (`Ema_Model_Code_Gen`) emits a
C program that recreates any model, and an extractor over that program yields the module list,
each module's process model, the stream wiring with both indices, the statistic wires with their
source statistic and destination instat index, and the transceiver channel counts. The tooling is
outside the repository under `~/netlab-oracles/opnet/ema/`, because the generated program is the
reference's output; `sim/docs/node-models.md` records what it found.

**What it validated.** Thirty-one devices were read. The ethernet family's structure was already in
`spec-ethernet-arp.md`, studied by hand, so the ethernet half of those
thirty-one is first of all a check on that document -- and apart from one line it holds. The hub's wiring (`hub_rx<n>` into stream `n` of the hub, out of stream
`n` to `hub_tx<n>`, receiver `busy` into instat `n`), the switch's convention (MAC source stream 1
to switch destination stream `n`, back out of switch stream `n` into MAC stream 1, MAC stream 0 to
its transceivers), and the workstation's `hub_rx_0_0`/`hub_tx_0_0` naming are each exactly what
the spec records. `EthBuilder::add_hub` reproduces `ethernet4_hub_adv` in every stream index and
every statistic wire; `add_station`'s two statistic wires match `ethernet_station_adv`'s, instat 0
for the transmitter and instat 1 for the receiver.

**What it found wrong.** The spec's switch stream convention said "stream 0 of each MAC is
towards its transceivers", and the builder followed it. The model's own generated text says
`hub_rx_to_mac_00` is source stream 0 / destination stream **2** and `mac_0_to_hub_tx0` is source
stream **2** / destination 0: the transceivers sit on MAC stream 2, stream 1 is the dispatch, and
on a station stream 0 is the higher layer. `ethernet4_bridge_adv` is identical. `add_station` and
`add_switch` are corrected, the spec line with them.

Nothing behavioural rested on it, and that is the point: the MAC and the bridge find a transceiver
stream by asking whether the module at its far end is one, never by index
(`out_stream_to_transceiver`), so 39/39 passed either way. A structural error that no behavioural
suite can see is exactly what a structural test is for, so the `[node]` cases of
`netlab_ethernet_tests` now pin `ethernet4_hub_adv`, `ethernet4_switch_adv` and
`ethernet_station_adv` module for module, stream for stream and wire for wire, in both
directions. A fourth case holds the coax MAC apart: `eth_mac_v2` reads its streams by number, 0
for the bus and 1 for the higher layer, so `add_coax_station` must not be renumbered -- and the
first attempt at this change did renumber it, which that case would have caught.

**What it opened.** `ethernet_station_adv`'s transceivers declare four channels each and wire all
four into MAC streams 2..5; ours build one. Nothing read so far says why, or whether traffic can
reach channels 1 to 3, and `node-models.md` section 3 records it as open rather than resolved.

**What it measured.** The thirty-one devices name 44 process models and we have 19. Thirteen of the
twenty-five absences are genuine -- `dhcp_mgr` (eleven devices), `server_mgr` (six),
`oms_resource_manager` (six), `igrp` (five), `ip_system_management` (five), `legacy_protocols`
(four), `rrp_mgr` (three), plus `fddi_mac_v4`, `tr_mac_op_v2`, `fddi_hub_proc`, `tr_hub_proc` and
`ip_vpn_config`. The `ams_*` and `frms_*` entries are our own naming of layers we do implement
(`atm.md` section 15a records that for ATM; `framerelay.md` does not for Frame Relay).

**A second disagreement, found and left for its own change.** `framerelay.md` says `fr_access`
puts the higher layer on stream 0 and port *p* on stream *p*+1, and `access.cpp` implements it:
it reads `op_intrpt_strm()` and takes `strm - 1` as the port. `fr4_station_adv` is the reverse --
port *p* is FRAD stream *p* and the application is stream N, the port count. Unlike the ethernet
case this index is load-bearing, because `fr_access` reads the number instead of discovering the
far end, so correcting it means changing the process model and the builder together. Recorded in
`node-models.md` section 4a; not touched here.

**The coax station confirmed the spec and our constants.** `ethcoax_station_adv` has its MAC
leave stream 0 for the bus transmitter and stream 1 for `eth_mac_intf` -- the opposite of the
point-to-point station, which is why `add_coax_station` must not be renumbered with it -- and its
three input wires arrive on instat 0, 1 and 2 for the deference variable, the receiver's collision
status and the transmitter's `busy`, exactly as `kBusDeferenceInstat`, `kBusCollisionInstat` and
`kBusTransmittingInstat` have it. The one structural difference is a recorded design choice: the
reference drives carrier and collision from the station's own bus receiver, we from one medium
process per segment, so two of a coax station's wires leave a module of another node and a
per-node comparison cannot see them. The test states that instead of omitting them.

**Something our bridge already covers.** `fddi16_switch_adv` and `tr16_switch_adv` have the same
seventeen-module shape as `ethernet16_switch_adv` and run the very same `bridge_dispatch_v2`;
only the per-port MAC differs. What those devices need from us is a MAC, not a switch.

**What is not claimed.** Thirty-one of 404 node models have been read, and only the four devices
`EthBuilder` makes are held to them by a test. The other twenty-seven are recorded in
`node-models.md` and nowhere else, and the promoted attributes -- 84 on the ethernet gateway, 87
on the layer-3 switch -- are counted but not extracted field by field.

## 30. A third-party oracle: ns-3.46 on the saturated 802.11b DCF (measured 2026-12-19)

The twenty-nine sections above compare this simulator with the reference. This one compares it with
a simulator that is neither: ns-3.46, run over the same scenario so that the *shape* of a curve can
be checked when no reference capture exists. `sim/CONTRACT.md` permits exactly this and nothing
more - "Running them is not copying them." No ns-3 source was read into or copied into this tree.
The driver is written against ns-3's public API and lives outside the repository, in
`~/netlab-oracles/ns3/wlan-dcf-saturation/`, beside the OPNET captures; its `README.md` carries the
build recipe, since `libns3-dev` ships no example programs and `wifi-bianchi.cc` cannot be run.

### Why this case

`sim/docs/wireless.md` section 6.1 was the only place in the project where a published analysis and
this simulator disagreed and the document resolved the disagreement **in our favour by argument**:
the analysis charges `T_data + DIFS` for a collision and the standard charges an EIFS, so the gap
was recorded as the approximation showing. That argument had never been tested, and section 6.1
also says the ten-station point has the least headroom of any test on the branch. A third
implementation of the same standard is the cheapest way to find out which side is right.

### Matching the scenario

Taken from `sim/modules/wireless/tests/test_dcf.cpp`: n saturated stations and one sink, ad-hoc
(no AP, no beacons), basic access, no fragmentation, 802.11b DSSS long preamble, 11 Mbit/s data,
1023-octet MSDU, 10 000 000-bit buffers, measured over a window that ends exactly where the offered
load ends. The UDP payload is 995 octets so that the IP datagram - the MSDU the MAC is handed - is
1023, and ns-3 throughput is converted back to MSDU bits before comparison. All senders sit on a
1 m circle around the sink so their received power is identical and the capture effect cannot let
one of two overlapping frames through, which is the property our own test secures by keeping every
station within a metre of the others.

The contention parameters were printed from the live objects rather than assumed, and agree
exactly: slot 20 us, SIFS 10 us, CW [31, 1023]. `n = 1` is run as a control: a single station still
pays a mean backoff of 15.5 slots, so it must come out near 0.86 and not near 1.0.

### The one parameter that cannot be equalised

Measured through `WifiPhy::CalculateTxDuration` over the live sniffer stream: ns-3's data PPDU is
1059 octets / 963.0 us, which agrees with our 956.4 us once the 8-octet LLC/SNAP header is
accounted for, but **its ACK is 203.0 us - sent at 11 Mbit/s** where ours goes at the minimum
mandatory rate, 304 us. `ConstantRateWifiManager`'s `ControlMode` governs RTS/CTS and not the ACK,
and `AddBasicMode` cannot fix it either: ns-3 requires a control answer to share the **modulation
class** of the frame it answers, and 1 and 2 Mbit/s are DSSS where 5.5 and 11 Mbit/s are HR/DSSS.

That is not cosmetic. The ACK's length sits inside the EIFS a station defers after a frame it could
not decode, so ns-3's EIFS is 263 us where ours is 364 - the per-collision cost differs by 101 us.
Every absolute share is therefore incomparable, and the comparison below is made on **each model's
own two-station point**, which cancels it.

### The measurement

Ten seeds, a ten-second measured window each. ns-3's standard error on the mean is 7-9 kbit/s,
about 0.15 %, so the ordering below is not noise: the rise from two stations to five is 3.4 sigma.

Both builds are named, as section 1 requires. ns-3 is the Debian `libns3.46` shared objects,
driven by `dcf_sat.cc` compiled `-O2` with no sanitizers - a release build, since nothing here is
timed in wall-clock terms and only simulated quantities are compared. Our figures were re-measured
on 19 December 2026 on the same unoptimised Debug build with ASan and UBSan that `ctest` uses
(`netlab_wireless_tests "saturated-BSS throughput*" -s`) and reproduce `sim/docs/wireless.md`
section 6.1 to six digits: 0.859557, 0.841732, 0.808063 against the recorded 0.8596, 0.8417 and
0.8081. That matters here: the comparison is of simulated throughput, which the optimisation level
cannot move, so the thirty-fold speed difference between the builds is irrelevant to it.

| stations | ns-3.46 mean | share of ceiling | ns-3 rel. n=2 | Bianchi rel. n=2 | ours rel. n=2 |
|---|---|---|---|---|---|
| 1 | 5 329 339 bit/s | 0.8598 | 0.9409 | - | - |
| 2 | 5 664 310 bit/s | 0.9139 | 1.0000 | 1.0000 | 1.0000 |
| 5 | 5 700 238 bit/s | 0.9196 | **1.0063** | **1.0069** | **0.9793** |
| 10 | 5 499 239 bit/s | 0.8872 | 0.9709 | 0.9690 | 0.9401 |

### What it settles, and what it does not

**ns-3 and Bianchi agree with each other to within 0.2 percentage points on every step**, which is
the first thing worth recording: a real standard-compliant simulator that does charge an EIFS lands
on an analysis that charges none. The collision cost is not what separates them.

Against that pair, our five-to-ten slope is right (-4.00 % against -3.53 % and -3.76 %) and our
two-to-five step is **wrong in sign** (-2.07 % against +0.63 % and +0.69 %). The EIFS cannot
explain a wrong sign: the rise is the same size whether a collision costs a bare DIFS (Bianchi) or
a 263 us EIFS (ns-3), so a 364 us EIFS does not invert it. The disagreement is localised to the
five-station point and to the backoff process rather than to the deference arithmetic.

### Which mechanism: measured, not inferred

The oracle localises the disagreement to a station count; it does not say whether five stations
collide too often here or lose too much per collision. The test's overlap counter could not answer
that either, because it charged a three-station collision two overlapping pairs, so summing it
over-counts attempts while summing events under-counts them. `test_dcf.cpp` now groups
transmissions that start in the same slot into collision **events**, charges each event its own
size in attempts, and reports the probability directly:

| stations | measured p | analysis p | ratio | measured bit/s | analysis eq. fed our p | ratio |
|---|---|---|---|---|---|---|
| 2 | 0.0552 | 0.057 | 0.968 | 5 327 780 | 5 348 267 | 1.0038 |
| 5 | **0.1930** | **0.178** | **1.084** | 5 217 300 | 5 291 346 | 1.0142 |
| 10 | 0.2825 | 0.287 | 0.984 | 5 008 608 | 5 049 385 | 1.0081 |

The last two columns are Bianchi's throughput equation fed **our own measured p**, with our
timings and `T_c = T_data + EIFS`; it reproduces our measured throughput to under 1.5 % at every
point. So the per-collision cost accounting is right - which is the second independent reason to
stop blaming the EIFS - and the collision probability is the outlier. It agrees with the analysis
at two stations (0.968x) and at ten (0.984x) and is **8.4 % high at five**, which is exactly where
the throughput curve bends the wrong way.

That is as far as measurement takes it. Which line of code produces the extra five-station
collisions is a reading job, and findings W1 and W7 are where it should start: both are about the
backoff, and W7 - the absent tie-break that lets a backoff expiring into a reception win - is
already VERIFIED against the reference.

None of this closes `wireless.md` open item 2: ns-3 is not the reference simulator.
