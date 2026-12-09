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
| `op_cvov` | output vectors → **tab-separated** text. Required: `m` (base **names**, not file names: a name *including* `-DES-<run#>` selects one run, a name without it matches every run of that base - so `fetch_reference.sh` passes the base name with no `.ov` extension, which also picks up the `-DES-<n>` suffix the runner appends) and `output_file_path`. `-vector_data` with `vector_data_format` emits the series; `-vector_header` with `vector_header_format` emits one summary row per statistic. `-vector_patterns` restricts the output to matching hierarchical names, with `*` for one item and a leading or trailing `...` for any prefix/suffix; it is a `<string list>` preference, so all the patterns go into **one comma-separated value** - a repeated `-vector_patterns p` pair is a second assignment of the same preference and only the last pattern would survive. `-vector_min_time`/`-vector_max_time` clip the window; `time_precision`/`data_precision` default to 12 decimal digits. `-scalar` extracts scalar information. |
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
statistics at all (`#@selection`: `probe=<file>` or `gstats`) and, for a summary or scalar export,
the interval it was clipped to (`#@window`). So the parser never has to guess a layout and a
reviewer can see what produced each number.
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
* the probe route aborts the run; `-record_gstats TRUE` is the route that works.
* `-record_gstats TRUE` records **global** statistics only. That is the biggest constraint on what a
  case can compare, and it is not a detail of the tooling: a statistic a model registers locally has
  no capture route at all today, which is what `StatTarget::opnet_unreachable` exists to record.

The text layouts the parsers were written for were wrong in both modes; section 12 has the measured
ones and the parsers now check their own column labels against the declared format.

## 6. What is validated so far

| case | what it checks | reference | verdict today |
|---|---|---|---|
| `ptp-link-throughput-delay` | one periodic source over a 1 Mbit/s point-to-point link with 2 ms delay: link throughput and end-to-end delay. Also covers the `.nlm` path (the model is written, read back and instantiated). | analytic, **exact** (100000 bits/s; 1 ms transmission + 2 ms propagation) | pass |
| `mm1-queue` | source → autonomous-service FIFO → sink built from the standard process models on the FSM/KP engine: sojourn time, bit rate, packet rate, mean number in the system. Runs on 2 partitions / 2 threads, so the gate exercises the parallel engine; `chains > 1` builds several independent queues and spreads them over the partitions (used by the determinism test) | analytic, M/M/1 closed form (`W = 1/(µ-λ)`, `L = ρ/(1-ρ)`, throughput = λ), with Little's law tying the four together | pass |
| `aloha-bus-collisions` | 120 transmit-only stations and one monitor on a shared bus, all taps at the same position: useful throughput and collision loss | analytic, unslotted ALOHA (`S = G e^{-2G}`, loss `1 - e^{-2G}`) | pass |
| `eth-coax-bus-csmacd` | four stations on one 10Base2 coaxial segment, built from the ethernet module's own process models through `EthBuilder` (bus MAC, deference process, bus transceivers, bus medium). Collision-free by construction - the periodic streams are staggered by interval/stations and the runner refuses the case if that stops holding - so the frame delay, the offered and carried load and the attempts per frame are all exact. Checks the frame geometry (payload + 208 bits, preamble included), the tap-to-tap propagation, the span of the delay statistic, that nothing is lost or duplicated, and that an idle medium costs one attempt per frame | analytic, **exact** (121.05 us; 100 kbit/s in and out; 1 attempt) | pass |
| `ip-forward-chain` | four-hop IP chain: per-hop delay accumulation and lossless forwarding | pending | blocked on the `ip` module |
| `tcp-transfer` | one TCP transfer over a bottleneck: throughput and segment delay | pending | blocked on the `tcp` module |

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

**Nothing is validated against the real reference simulator yet.** Every passing comparison above is
against closed-form theory, which is a strong check of our arithmetic and of the mechanisms
(transmission and propagation delay, queueing, collision detection, the random streams) but says
nothing about *fidelity to OPNET's choices* where OPNET had a choice. The reports state this on
every line.

That sentence now has a measured reason behind it rather than "the VM is down" (section 12): the
reference simulator runs, ten seeds of one of its own scenarios have been captured through this
harness end to end, and the blocker is that **no shipped scenario can be reproduced with today's
modules and no scenario of ours exists on its side yet**. The three specific obstacles are written
up as issues E-V1 (no comparable scenario), E-V2 (only global statistics can be captured, and the
coax MAC has exactly one) and E-V3 (the probe route aborts the run) in `sim/docs/ethernet.md`.

Caveats recorded in the reference files themselves:

* the ALOHA closed form assumes a Poisson offered process, while the real one is a superposition of
  renewal processes with a hard minimum gap of one packet time, which collides slightly less often;
  the measured bias is below 1% at G = 0.4 and the bands (2-3%) are sized for it. The case therefore
  tests the collision mechanism and the vulnerability period, not the ALOHA formula to high
  precision.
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

## 7. Determinism

`netlab-validate determinism <case>` re-runs a case for 1/2/4 partitions × 1/2/4/8 threads (seven
configurations) and compares every per-seed number **bit for bit** - `std::bit_cast` to `uint64`,
not a tolerance, because the contract is bit-identical and a tolerance would hide exactly the bugs
this is looking for. The first difference is reported with the statistic, the seed and both values.

The test suite runs this for the point-to-point case with four independent links (eight nodes, so
four real partitions), for M/M/1 (where the source's random stream and the queue live on different
nodes), for M/M/1 with **four independent chains** and for the shared bus.

The four-chain variant exists because the other three cannot find what this check is looking for.
`run_mm1` places chain *i* on partitions 2i and 2i+1 modulo the partition count, so with one chain
it only ever occupies two partitions however many are asked for; the bus case is single-partition
by construction; and the four-link point-to-point model has no randomness at all. Four chains give
four busy partitions, a cross-partition stream per chain and twelve independent random streams - a
*stochastic* model genuinely cut four ways, which is the risk the contract is about. The test also
asserts that the four chains produce different numbers, since a determinism check over identical
chains would pass for the wrong reason.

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
4. **Check it runs**: `netlab-validate run <id>`, then
   `netlab-validate determinism <id>`.
5. **Capture the reference numbers** when the scenario exists on the reference side. Besides
   `opnet_scenario` the case must say how that run records its statistics - `opnet_probe` (the
   `.pb.m` probe file as the VM sees it) or `opnet_record_gstats = true` - because the batch runner
   records nothing without one of them. Then `netlab-validate capture-reference <id>` writes
   `opnet.ref`, which takes precedence automatically.

A case that cannot run yet is written anyway, with `state = Pending` and a `blocked_by` saying what
it waits for; it appears in every report as `no-reference` with the reason, and its description must
say how to enable it. That is what the two pending cases are.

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

The suite target passes `--require-pass 8`, and that number is load-bearing. A missing reference
file is not an error - the statistic becomes `no-reference`, which is the normal state of a case
whose scenario has not been captured yet - so without the gate a rename, a deletion, a typo under
`sim/validation/reference/` or a stale `NETLAB_VALIDATE_REFERENCE` in the environment would turn
eight passing comparisons into zero and the test would still exit 0 having compared nothing at all.
Eight is the total of the ready cases' statistics (2 + 4 + 2); adding a ready case means raising
it.

## 11. Known gaps

* No `opnet.ref` exists **under `sim/validation/reference/`**: no *case* is validated against the
  real simulator yet. The machinery is no longer the reason - ten seeds of a real scenario have
  been captured, parsed and folded into a reference file (section 12) - the reason is that no
  comparable scenario exists on the reference side (`sim/docs/ethernet.md`, issue E-V1).
* The export parsers and the command construction **have** now been run against the real tools
  (section 12), and were wrong in four places, all fixed: both body layouts, the meaning of
  `-ov_file`, the need for a narrowing pattern, and the probe route. Three of the open questions
  listed here before are settled:
  - a `<string list>` preference does take one comma-separated value on the command line: the
    ten-seed capture passed its pattern that way and matched exactly one statistic each time.
  - the base name handed to `-m` does pick up the run's `-DES-<n>` output set, as the help said.
  - the composition of a *global* statistic's hierarchical name is `<group>.<statistic>` with no
    node path - measured. The composition of a *local* one is still unknown, because no capture
    route reaches a local statistic (issue E-V2).
* The scalar text layout is guessed: the scalar parser is deliberately loose (name, then a number)
  and is the least trustworthy part of the module. The vector path is the one to rely on. (The
  module originally drove `op_cvos` here; reading the batch tools' help showed that a batch run
  never produces the `.os` container that converter reads, so the scalar mode now goes through
  `op_cvov -scalar`.)
* The equivalence bands of the two pending cases, and the statistic owners and names they use, are
  placeholders taken from `spec-ip-icmp.md` and `spec-tcp.md` and must be confirmed against those
  modules when they land.
* The reference side is not reachable at all while the in-VM poller is down, so none of the above
  can be settled from here. Everything downstream of a capture is exercised against a test double
  of the scripts and against hand-written staging samples, and the capture path refuses rather than
  guesses: a case with no statistic selection, a staging file with no seed, a reference with fewer
  than two runs, a summary export that was not clipped to the case's window, and a pattern that
  matches nothing or more than one statistic are all errors that name themselves.
* A case is one scenario at one operating point. Curves (throughput against offered load, delay
  against utilisation) would need a sweep dimension in the case definition; today a curve is several
  cases.

---

## 12. The first real runs of the reference simulator (2026-12-09)

Until this date nothing in this project had ever run the reference simulator: its VM had no C
compiler, so every `op_runsim` ended in `sim_load_repos_load` ("Error encountered rebuilding
repository"). With Visual C++ 2005 (VC8) and the Windows SDK headers/libraries installed in the
VM, the simulator builds its object repository and runs. The facts below were MEASURED, not
guessed, and replace the corresponding guesses in section 5. The raw exports are kept outside
this repository (`~/netlab-oracles/opnet/first-capture/`); only numbers and layout facts belong
here.

### What was run
`op_runsim -net_name <project>-<scenario> -record_gstats TRUE -duration 300 -seed 1001
-ov_file <base> -log_file <base> -noprompt` on one of the simulator's own example scenarios
(a shared coaxial Ethernet LAN). 319,787 events, 300 s simulated, 0.09 s wall clock.

### Facts that change our tooling
1. **A batch run collects nothing by default.** Without `-record_gstats TRUE` the run produces an
   output-vector container with no vectors at all (our first run: 700 events, an empty export
   whose only line was the column header). `-record_gstats TRUE` records every global statistic
   regardless of probes and is the setting to use for a capture.
2. **`-probe <name>` crashed the run** ("program abort -- Invalid Memory Access", package Vos)
   on the scenario's own shipped probe file. Unresolved; do not pass `-probe` until it is. Global
   statistics are enough for the cases we compare.
3. **`op_cvov -vector_data` crashes the same way when it is asked for every vector** and only
   works when `-vector_patterns "<statistic>"` narrows the selection. `fetch_reference.sh` must
   therefore always pass a pattern, and a case definition may not fall back to `*`.
4. `op_cvov -vector_header -vector_header_format HOSF#tT-vsmM` does work for all vectors at once.

### The layouts, as observed
Both exports are tab-separated with CRLF line endings; simulation times are seconds printed with
12 digits after the point.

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
the tool's own help. A statistic that was never written still gets a row, with `# elements` equal
to the number of objects that registered it and every other column 0.

`-vector_data -vector_data_format HOS#` writes, per statistic: one EMPTY line, then the preamble
lines `Hierarchical name`, `Object`, `Statistic`, `Number of values` (tab, then the value), then
the column header line `Sim time<TAB>Value`, then one `time<TAB>value` row per sample. Without a
format string the preamble additionally carries `Report`, `File`, `Start date`, `Start time` and
`Annotation` (the date and time print as `unspecified`). The parser must skip the leading empty
line and must not assume a fixed preamble length.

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

### A second thing that is a path and a thing that is not

`-ov_file` is a result-set **name**, resolved against the model directory (`mod_dirs`), not a path.
Given a path the run completes normally - banner, event count, "Simulation Completed" - and writes
no container anywhere, and the conversion then fails with `Unable to find .ov file "<path>"` after
the simulation has been paid for. The converter's `-output_file_path`, by contrast, does take a
real path, and a UNC path into the shared folder works there. So a capture runs both tools with the
current directory set to the model directory and a plain base name, and only the text comes out
through the share. Each seed then deletes its own container, log and tables: the model directory is
the only directory the simulator looks in, and a seed list would otherwise fill it with one result
set per seed.

### What `-record_gstats TRUE` actually gives you

**Global statistics only.** All 37 names in the real export are of the form
`<group>.<statistic>` - `Ethcoax.Delay (sec)`, `TCP.Segment Delay (sec)`, `Ftp.Upload Response
Time (sec)`, `IP.Number of Hops`, ... - with no node path anywhere. Not one per-module name. Since
`-probe`, the route that collects a probe file's own vectors, aborts the run, **a statistic a model
registers locally has no capture route today.**

That is the single biggest constraint on what a case can compare, and it is not a tooling detail.
Reading the installed coax MAC shows it registers eleven statistics `OPC_STAT_LOCAL` and exactly
one of them, `Ethcoax.Delay (sec)`, a second time `OPC_STAT_GLOBAL`. Our module makes the same
split, which is a fidelity check that passed - but it means one capturable number per coax
scenario. `StatTarget::opnet_unreachable` records that per statistic, so a case can still compare a
local number against theory and say honestly why it has no captured counterpart.

### Ten seeds, end to end

Ten runs of the same scenario (seeds 1001-1010, 300 simulated seconds, `-record_gstats TRUE`) were
captured through `fetch_reference.sh`, parsed by `netlab-validate parse-export` and folded into a
reference file. This is the first time anything in this project has done that. The staging files
and the reference file are kept outside the repository, in
`~/netlab-oracles/opnet/coax-lan-10seeds/`; the numbers below are the result, reduced over the
window [110, 300) s with our own reductions:

| seed | samples | mean delay (s) | frames/s |
|---|---|---|---|
| 1001 | 1674 | 0.0028971072930968 | 7.04 |
| 1002 | 1865 | 0.0027739044095896 | 7.88 |
| 1003 | 1547 | 0.0027144516752796 | 6.37 |
| 1004 | 2336 | 0.0040673168481841 | 10.55 |
| 1005 | 2466 | 0.0054895058999481 | 11.04 |
| 1006 | 2923 | 0.0061648000850910 | 13.42 |
| 1007 | 3429 | 0.0062441640224361 | 16.26 |
| 1008 | 4041 | 0.0064205799027422 | 19.51 |
| 1009 | 1350 | 0.0027126703546314 | 5.32 |
| 1010 | 1496 | 0.0027956588715165 | 6.10 |

Mean over the ten runs: **4.228 ms**, standard deviation 1.659 ms (39.2 % of the mean), standard
error 0.525 ms, 95 % confidence interval ±1.19 ms. The per-seed values span 2.713 ms to 6.421 ms, a
factor of 2.37; the offered frame rate spans a factor of 3.67.

Those two factors are the empirical answer to the question section 1 of this document is built
around. A single replication of this scenario could have reported a mean MAC delay of 2.7 ms or of
6.4 ms with equal honesty, and nothing in a single run would have said which. Any comparison that
had been declared "1:1 agreement" or "15 % disagreement" from one run of each side would have been
measuring the seed. The harness refuses a single replication by design, and that refusal has now
been justified with the reference simulator's own numbers rather than with an argument.

### What this capture is *not*

It is not a comparison. This scenario cannot be reproduced with today's modules - its traffic is
the standard application/profile framework plus H.323 call signalling - so there is no number of
ours to put beside those ten. It is kept as an oracle of the reference simulator's behaviour and as
the end-to-end proof that the capture path works; it is deliberately **not** checked in under
`sim/validation/reference/`, where it would look like a case's reference. The scenario that *can*
be compared is described in `eth-coax-bus-csmacd`'s `opnet_note` and has to be built on the
reference side first (`sim/docs/ethernet.md`, issue E-V1).

### The parsers, afterwards

Both body parsers were wrong on the first line of the body and are now label-driven: the labels the
converter prints are tabulated per format letter, so a body that does not match its declared
`#@format` is a parse error with a line number instead of numbers read out of the wrong column.
Cross-checks that now hold on real data:

* the series export of a statistic and the summary export of the same run agree exactly: 1674
  samples over [105.479653860246, 288.600057677434] s from both the short (`HOS#`) and the default
  (`HOSRFdha#`) preamble form, and the mean we compute from the series equals the converter's own
  `Sample Mean` column to all twelve printed digits (0.002580822527), as do its Min Val and Max Val.
* a summary row for a statistic that was registered but never written - `# elements` equal to the
  number of objects that registered it and 0 in every other column - is refused by name instead of
  becoming a reference value of 0.
* three excerpts of the real exports are checked in as parser fixtures
  (`tests/data/export_real_*.txt`): numbers only, with their provenance inside each file.
