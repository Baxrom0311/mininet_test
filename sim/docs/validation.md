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

* **A case needs several seeds.** `ValidationCase::validate()` refuses a ready case with fewer than
  two, and the shipped ones use 3 (for a deterministic model) to 20.
* **A warm-up must be discarded.** The measurement window is `[warmup_s, duration_s]`; every
  reduction that divides by time divides by that window's length.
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
| `p_TOST < α` | **pass** - equivalent within the band at this confidence level |
| `p_difference < α` **and** \|d\| > Δ | **fail** - significantly different and outside the band |
| otherwise | **inconclusive** - more seeds, or a wider band, or a real but small difference |
| no reference number for this statistic | **no-reference** |
| the statistic could not be measured | **error** |

`α = 1 - level`, `level` is per case and is 0.95 everywhere today.

**The equivalence band is part of the case definition, not of the comparison code.** It is declared
as `max(absolute, relative × |reference|)` and every statistic must declare one, otherwise the case
can never reach a positive verdict (and `validate()` refuses it). Choosing a band is a modelling
judgement and belongs in review: it says how close "the same" means for *this* quantity. A purely
relative band collapses to nothing when the reference value is zero; that is reported as
inconclusive with the advice to add an absolute floor, never as a failure.

**Degenerate samples.** A deterministic model gives the same number for every seed, so every
t-statistic is infinite and no test is defined. The comparison then degenerates to the exact check
`|d| ≤ Δ`, and the report says so in the note. This is the right answer for a quantity that has no
randomness, and the point-to-point case uses it with bands of 1e-9 (numerical noise, not
statistics).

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
| `op_runsim` | the batch runner. Required preference `net_name` (`<project>-<scenario>`); `duration` (default 1000 s), `seed` (default 128), `kernel_type` (`development`/`optimized`), `ov_file`, `ot_file`, `log_file`, `probe`, `probe_start_time`/`probe_stop_time`, `noprompt`. Unknown `-name value` pairs become model preferences. Without `net_name` it aborts. There is **no** sweep flag: a seed list has to be a loop over `op_runsim`, so `fetch_reference.sh` runs exactly one seed and `capture_reference()` loops over the case's seed list. |
| `op_cvov` | output vectors → **tab-separated** text. Required: `m` (base names of `.ov` files; a name including `-DES-<run#>` selects one run) and `output_file_path`. `-vector_data` with `vector_data_format` emits the series; `-vector_header` with `vector_header_format` emits one summary row per statistic. `-vector_patterns` restricts the output to matching hierarchical names, with `*` for one item and a leading or trailing `...` for any prefix/suffix. `-vector_min_time`/`-vector_max_time` clip the window; `time_precision`/`data_precision` default to 12 decimal digits. `-scalar` extracts scalar information. |
| `op_cvos` | the separate scalar container ↔ editable text (`-to_text`, `-from_text`, `-sort_key`). **Not reachable from a batch run:** no batch tool has an `os_file` or `scalar_file` preference, and `op_runsim`'s own help describes scalars as being recorded "in the .ov file". The `.os` container is a product of the GUI's scalar collection. The batch route to scalars is therefore `op_cvov -scalar`, which is what `fetch_reference.sh` uses for its `scalar_text` mode. |

The column-format vocabulary of `op_cvov` (used by both format strings): `H` hierarchical name,
`O` object name, `S` statistic name, `R` report, `F` file name, `d` date, `h` time of day,
`a` annotation, `#` element count, `t` min time, `T` max time, `m` min value, `M` max value,
`[` first value, `]` last value, `e` expected value, `-` sample mean, `v` variance,
`s` standard deviation, and a space for a filler column. The `vector_header` summary therefore
already carries the count, mean, variance and standard deviation per statistic, which is most of
what a comparison needs - but those columns cover the *whole file*, not the measurement window, so
the harness only accepts them for window-independent reductions (`mean`, `count`, `min`, `max`,
`last`, `sum`) and otherwise insists on the series export.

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

`capture-reference` runs `fetch_reference.sh` once per seed. Each invocation runs the scenario,
converts the result container to text inside the VM, and writes a **staging file**: the converter's
output, unmodified, behind a provenance block of ours that records the exact command and - crucially
- the column-format string the converter was given, so the parser never has to guess a layout.
Parsing is then a separate, offline step (`netlab-validate parse-export`), which means a staging
file can be re-parsed after a parser fix without touching the VM again.

`NETLAB_DRY_RUN=1` makes both scripts print their batch commands instead of running them; that is
how the command construction is tested without a VM.

### When the VM is not there

It usually is not: the poller inside the VM has to be running, and the VM is shared. The contract is
*never hang, never guess*. `probe_vm` checks the scripts, the helper, the shared folder and the
poller separately, each with a bounded timeout, and reports which one is missing together with what
to do about it. Nothing else in the harness depends on the VM: a case with no captured numbers is
compared against its analytic ground truth, every such comparison is marked `analytic` in the
report, and the case carries a warning line saying so.

**Status at the time of writing: the in-VM poller is not running** (requests have been piling up in
`~/windows_share/agent/in` since 2026-12-08), so no scenario could be captured and no `opnet.ref`
exists yet. Everything downstream of a capture is nevertheless exercised: the parsers run against
staging samples we wrote by hand, and the whole capture path (fetch → parse → map → reference file)
runs against a test double of the scripts in `tests/data/fake-tools`. The text layouts the real
converters emit are **unverified**; expect to adjust the series parser once the first real export is
in hand.

## 6. What is validated so far

| case | what it checks | reference | verdict today |
|---|---|---|---|
| `ptp-link-throughput-delay` | one periodic source over a 1 Mbit/s point-to-point link with 2 ms delay: link throughput and end-to-end delay. Also covers the `.nlm` path (the model is written, read back and instantiated). | analytic, **exact** (100000 bits/s; 1 ms transmission + 2 ms propagation) | pass |
| `mm1-queue` | source → autonomous-service FIFO → sink built from the standard process models on the FSM/KP engine: sojourn time, bit rate, packet rate, mean number in the system | analytic, M/M/1 closed form (`W = 1/(µ-λ)`, `L = ρ/(1-ρ)`, throughput = λ), with Little's law tying the four together | pass |
| `aloha-bus-collisions` | 120 transmit-only stations and one monitor on a shared bus, all taps at the same position: useful throughput and collision loss | analytic, unslotted ALOHA (`S = G e^{-2G}`, loss `1 - e^{-2G}`) | pass |
| `ip-forward-chain` | four-hop IP chain: per-hop delay accumulation and lossless forwarding | pending | blocked on the `ip` module |
| `tcp-transfer` | one TCP transfer over a bottleneck: throughput and segment delay | pending | blocked on the `tcp` module |

The statistic names the three ready cases compare were checked against the installed standard
models (read-only, `~/opnet_std/std`): `Traffic Sink.Traffic Received (bits)`,
`(bits/sec)`, `(packets)`, `(packets/sec)` and `Traffic Sink.End-to-End Delay (seconds)` are
registered exactly like that by the standard traffic sink, local and global; the standard source
registers `Generator.Traffic Sent (bits/sec)` and reads the attributes `Packet Interarrival Time`
and `Packet Size`. So a captured reference will line up with our owners and names without a
translation table, which is why the cases use those spellings rather than nicer ones.

**Nothing is validated against the real reference simulator yet.** Every passing comparison above is
against closed-form theory, which is a strong check of our arithmetic and of the mechanisms
(transmission and propagation delay, queueing, collision detection, the random streams) but says
nothing about *fidelity to OPNET's choices* where OPNET had a choice. The reports state this on
every line.

Caveats recorded in the reference files themselves:

* the ALOHA closed form assumes a Poisson offered process, while the real one is a superposition of
  renewal processes with a hard minimum gap of one packet time, which collides slightly less often;
  the measured bias is below 1% at G = 0.4 and the bands (2-3%) are sized for it. The case therefore
  tests the collision mechanism and the vulnerability period, not the ALOHA formula to high
  precision.
* the M/M/1 estimators are unbiased only asymptotically; the 200 s warm-up and 1800 s window leave a
  residual transient well inside the bands.
* the bus case runs in a single partition by construction (all taps are at the same position, so the
  lookahead between them is zero and the partitioner must keep them together). Multi-partition
  determinism is covered by the other two cases and by a four-link variant of the point-to-point
  case.

## 7. Determinism

`netlab-validate determinism <case>` re-runs a case for 1/2/4 partitions × 1/2/4/8 threads (seven
configurations) and compares every per-seed number **bit for bit** - `std::bit_cast` to `uint64`,
not a tolerance, because the contract is bit-identical and a tolerance would hide exactly the bugs
this is looking for. The first difference is reported with the statistic, the seed and both values.

The test suite runs this for the point-to-point case with four independent links (eight nodes, so
four real partitions), for M/M/1 (where the source's random stream and the queue live on different
nodes) and for the shared bus.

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
   carrying the derivation and the caveats. Add the closed form to `closed_forms()` in
   `tests/test_cases.cpp` so the file and the derivation are checked against each other.
4. **Check it runs**: `netlab-validate run <id>`, then
   `netlab-validate determinism <id>`.
5. **Capture the reference numbers** when the scenario exists on the reference side:
   `netlab-validate capture-reference <id>` writes `opnet.ref`, which then takes precedence
   automatically.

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

All three renderings are **byte-stable** for a given result - no wall clock, no paths, no container
iteration order, every number through one formatter - which is what makes the golden-file tests in
`tests/test_report.cpp` meaningful and lets a reviewer diff two reports. Exit status: 0 everything
compared passed (or there was nothing to compare), 1 a failure or an error, 2 only inconclusive,
3 the VM is unavailable, 64 a usage error.

`ctest` runs two targets: `netlab_validate_tests` (the unit, parser, golden and end-to-end tests,
with reduced variants of the cases) and `netlab_validate_suite`, which runs the real catalogue over
its full seed lists against the checked-in reference numbers. The second one is the test that would
notice a protocol regression, so it is in `ctest` and not only in a human's terminal.

## 11. Known gaps

* No `opnet.ref` exists: nothing is validated against the real simulator yet (section 5).
* The export parsers are unverified against real converter output (section 5).
* The scalar text layout is guessed: the scalar parser is deliberately loose (name, then a number)
  and is the least trustworthy part of the module. The vector path is the one to rely on. (The
  module originally drove `op_cvos` here; reading the batch tools' help showed that a batch run
  never produces the `.os` container that converter reads, so the scalar mode now goes through
  `op_cvov -scalar`.)
* The equivalence bands of the two pending cases, and the statistic owners and names they use, are
  placeholders taken from `spec-ip-icmp.md` and `spec-tcp.md` and must be confirmed against those
  modules when they land.
* A case is one scenario at one operating point. Curves (throughput against offered load, delay
  against utilisation) would need a sweep dimension in the case definition; today a curve is several
  cases.
