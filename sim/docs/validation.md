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
| `ptp-link-throughput-delay` | one periodic source over a 1 Mbit/s point-to-point link with 2 ms delay: link throughput and end-to-end delay. Also covers the `.nlm` path (the model is written, read back and instantiated). | analytic, **exact** (100000 bits/s; 1 ms transmission + 2 ms propagation) | pass |
| `mm1-queue` | source → autonomous-service FIFO → sink built from the standard process models on the FSM/KP engine: sojourn time, bit rate, packet rate, mean number in the system. Runs on 2 partitions / 2 threads, so the gate exercises the parallel engine; `chains > 1` builds several independent queues and spreads them over the partitions (used by the determinism test) | analytic, M/M/1 closed form (`W = 1/(µ-λ)`, `L = ρ/(1-ρ)`, throughput = λ), with Little's law tying the four together | pass |
| `aloha-bus-collisions` | 120 transmit-only stations and one monitor on a shared bus, all taps at the same position: useful throughput and collision loss | analytic, unslotted ALOHA (`S = G e^{-2G}`, loss `1 - e^{-2G}`) | pass |
| `eth-coax-bus-csmacd` | four stations on one 10Base2 coaxial segment, built from the ethernet module's own process models through `EthBuilder` (bus MAC, deference process, bus transceivers, bus medium). Collision-free by construction - the periodic streams are staggered by interval/stations and the runner refuses the case if that stops holding - so the frame delay, the offered and carried load and the attempts per frame are all exact. Checks the frame geometry (payload + 208 bits, preamble included), the tap-to-tap propagation, the span of the delay statistic, that nothing is lost or duplicated, and that an idle medium costs one attempt per frame | **the reference simulator, 10 seeds** (`opnet.ref`), and analytic underneath | **pass** - see below |
| `rip-convergence` | the project's first routing-protocol comparison. Five pure serial routers in a line, RIP on every connected interface with the reference model's own defaults, link 2 broken at 60 s. Compares the forwarding table of every router at **three** instants - converged, mid-break with the poisoned routes still held, and final (60 metrics, each of which must agree exactly) - the update traffic the network generates and the part of it that is delivered, the message counts of three senders and two receivers, and - as a distribution - when each router's table reached the converged state | **the reference simulator, 60 seeds** (`opnet.ref`, two channels: probes and the OT routing-table report), and analytic underneath - including a closed form for `r2`'s convergence time | **pass**, 72 of 72 - see sections 12.1, 12.2 and 14 and `sim/validation/cases/rip-convergence.md`. Of its two open disagreements R-V1 is now closed as not reproducible (it was measured against a seed lattice) and R-V2 stands: `sim/docs/rip.md` |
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

The coax case's four patterns are no longer among the guesses: they are the ones a real capture
matched. Note what the capture cost: the three local patterns as first written
(`...s1.Ethcoax.<statistic>`) would have matched **nothing**, because a probe that names a module
puts the module in the hierarchical name. That is exactly the failure the paragraph above says is
"a named error rather than silent data loss", and it was - the conversion came back empty and said
which pattern produced it.

**Two cases are now validated against the real reference simulator** (2026-12-10). The first was
`eth-coax-bus-csmacd`; its reference numbers come from ten runs of a scenario that exists on the
reference side, built by an EMA program rather than by hand (section 13). The second is
`rip-convergence`, from sixty runs of a five-router scenario built the same way (twenty at first;
section 12.2 measures why that was not enough for its five distributional comparisons), and it is the
first comparison in the project that is about a *protocol's decisions* rather than a link's
arithmetic: 60 of its 72 compared numbers are metrics in a forwarding table, read at three
instants - converged, mid-break while the poisoned routes are still held, and final - and they
have to agree exactly or not at all (section 14). The other three cases are still checked against closed-form theory only, which is a
strong check of our arithmetic and of the mechanisms (transmission and propagation delay, queueing,
collision detection, the random streams) but says nothing about *fidelity to OPNET's choices* where
OPNET had a choice. The reports say which of the two each line rests on.

### The first simulator-vs-simulator comparison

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
their side and 0 on ours. It is quantified, left unfixed and written up as issue **E-V5** in
`sim/docs/ethernet.md` - with the note that a statistic's *shape* has to be compared on the series,
not on a reduction, which is a lesson for every case after this one.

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

The suite target passes `--require-pass 12`, and that number is load-bearing. A missing reference
file is not an error - the statistic becomes `no-reference`, which is the normal state of a case
whose scenario has not been captured yet - so without the gate a rename, a deletion, a typo under
`sim/validation/reference/` or a stale `NETLAB_VALIDATE_REFERENCE` in the environment would turn
twelve passing comparisons into zero and the test would still exit 0 having compared nothing at
all. Twelve is the total of the four ready cases' statistics (2 + 4 + 4 + 2); adding a ready case
means raising it.

The suite's cost is dominated by two cases: M/M/1 (20 seeds x 2000 simulated seconds) and, since
the coax case was paired with its ten captured reference runs, `eth-coax-bus-csmacd`
(10 seeds x 100 s, about 25 s of wall clock each). The ten seeds are not there to average anything
- the case is deterministic on both sides - but the comparison is paired against ten reference
runs, and the harness runs the case's seed list on our side. `netlab-validate determinism
eth-coax-bus-csmacd` pays the same list over seven requested configurations, which is why the
determinism gate for this case lives in `netlab_validate_tests` on a reduced variant rather than
in the suite.

## 11. Known gaps

* Three of the four ready cases still have no `opnet.ref`: `eth-coax-bus-csmacd` is validated
  against the reference simulator, `ptp-link-throughput-delay`, `mm1-queue` and
  `aloha-bus-collisions` are not. Nothing blocks them that blocked the coax case - the scenario
  builder route of section 13 applies to all three - but each needs its own scenario written, and
  the point-to-point and M/M/1 cases need the reference-side statistic names confirmed first
  (`Traffic Sink.*` is attested, the link throughput's direction suffix is not).
* **The coax comparison covers one operating point only**, and it is the collision-free one. No
  contention mechanism (backoff, jam, the collision counter, the deference timer) has been compared
  with the reference simulator yet.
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
* The equivalence bands of the two pending cases, and the statistic owners and names they use, are
  placeholders taken from `spec-ip-icmp.md` and `spec-tcp.md` and must be confirmed against those
  modules when they land.
* The reference side is not reachable at all while the in-VM poller is down, so none of the above
  can be settled from here (it was up throughout 2026-12-10; a ten-seed capture of the coax case
  is about eight minutes of wall clock, most of it the poller's one-second polling interval). Everything downstream of a capture is exercised against a test double
  of the scripts and against hand-written staging samples, and the capture path refuses rather than
  guesses: a case with no statistic selection, a staging file with no seed, a reference with fewer
  than two runs, a summary export that was not clipped to the case's window, and a pattern that
  matches nothing or more than one statistic are all errors that name themselves.
* A case is one scenario at one operating point. Curves (throughput against offered load, delay
  against utilisation) would need a sweep dimension in the case definition; today a curve is several
  cases.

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

## 14. A routing table is not a statistic: the OT channel (2026-12-10)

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
