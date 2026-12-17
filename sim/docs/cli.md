# netlab(1) — the NetLab simulation driver

Library `netlab_cli` (+ `netlab_cli_registry`), executable `netlab`, namespace `netlab::cli`,
module dir `sim/modules/cli`. Depends on `core`, `model`, `netmodel`, `process`, `results`, `rng`
(and, for `dump`/`pack`, on the `netlab_model_json` codec that also backs `nlmdump`/`nlmpack`).

## NAME

netlab — build, run, sweep and inspect NetLab simulations

## SYNOPSIS

```
netlab run    <model.nlm|model.json> [options]
netlab batch  <model.nlm|model.json> --out DIR (--seeds A,B,C | --seed-count N) [options]
netlab stats  <run_dir>... [options]
netlab dump   <model.nlm> [--out FILE] [--indent N]
netlab pack   <model.json> --out <model.nlm>
netlab verify <model.nlm|model.json> [--strict] [--format F]
netlab info   [--what KIND] [--fsm MODEL] [--format F]
netlab help | --help | version | --version
```

Every subcommand has `--help` (`-h`). Long options only; `--name VALUE` and `--name=VALUE` are
equivalent; a bare `--` ends option parsing. An unknown or misspelt option is always an error —
nothing is silently ignored.

## DESIGN RULES

These are the properties the module is built and tested against; they are not merely intentions.

1. **No hidden state.** The tool reads no environment variable, no configuration file, no home
   directory and no registry. Everything that affects a run is on the command line or in the
   model file. (This is the one deliberate departure from the reference tool, `op_runsim`, whose
   ~250 preferences come from six mechanisms. Their precedence is fixed and, in descending order:
   an environment file `.ef` in a `mod_dirs` directory, **then** the command line, then shell
   variables, then the environment database `env_db`, then a product environment file
   `<product>.ef` under `<reldir>/sys/configs/global_prefs`, then — on Windows — registry
   variables; the built-in defaults sit below all six. So an `.ef` file silently overrides what
   was typed on the command line, which is exactly the kind of surprise this rule exists to
   avoid. We keep the useful part — one uniform option table printed by `--help` — and drop every
   implicit layer.)
2. **Standard output carries the result, standard error carries diagnostics.** Progress
   (`--progress`), warnings and error messages never appear on stdout, so a pipe only ever sees
   data. A command that cannot produce a result writes nothing at all to stdout. The one
   deliberate subtlety: `verify`'s list of problems *is* its result, so it goes to stdout even
   when the verdict is "invalid" and the exit code is 3.
3. **Deterministic output.** Printed order never depends on the file system, a hash container or
   the wall clock: statistics are sorted by `(owner, name)`, runs appear in the order given on the
   command line, sweeps in seed order, registry listings sorted by name. The only wall-clock
   output in the whole tool is printed by `--wall-time`, on request, and never into a run
   directory.
4. **Byte-identical runs by construction.** The same command twice writes byte-identical run
   directories. Changing only `--partitions` or `--threads` leaves every file identical except
   `manifest.json`, which records the schedule on purpose — results, including `meta.bin`
   with its configuration hash, do not depend on them. Nothing is excluded from the comparison
   by filtering: the run directory simply contains nothing that is not a result or an explicit
   part of the configuration (see *RUN DIRECTORY*).
5. **Models come from a registry, not from the CLI.** The driver knows no protocol. It lists and
   instantiates whatever the modules in the build registered (see *PLUGINS*).

## netlab run

Loads a model, instantiates the network (`netlab::netmodel` + the registered process models),
runs the simulation on the partitioned parallel kernel and writes a results run directory.

| Option | Meaning |
|---|---|
| `--scenario NAME` | scenario to run; default the model's first scenario |
| `--seed N` | random seed (unsigned 64-bit); default the scenario's seed |
| `--seeds A,B,C` | run once per seed into `<out>/seed-<N>`; same as `netlab batch` (needs `--out`, refuses `--seed`) |
| `--duration T` | simulated duration; default the scenario's duration |
| `--partitions N` | requested partition count, 1..4096 (default 1) |
| `--threads N` | worker threads, 1..1024 (default 1); never changes results. The kernel creates `min(--threads, partitions)` of them, and that effective count is what the summary and `manifest.json` call `threads` |
| `--out DIR` | results run directory; omitted (or empty) means "run but write nothing" |
| `--stats SEL` | also collect the sample series of the matching statistics; repeatable and comma separated |
| `--trace` | write the event trace to `<out>/trace.txt` |
| `--progress` | print simulation-time progress to **stderr** |
| `--allow-missing-processes` | modules whose process model is not registered become inert instead of an error |
| `--force` | replace a non-empty output directory (only if it is a netlab run directory, see *RUN DIRECTORY*) |
| `--wall-time` | additionally print wall-clock timings (the only non-deterministic output) |
| `--format F` | summary format: `text` (default), `csv`, `json` |

`T` is a number with an optional unit: `ps`, `ns`, `us`, `ms`, `s`/`sec`/`secs`, `min`, `h`; no
unit means seconds. `10`, `250ms`, `1.5ms`, `2min` and `1h` are all valid. The value must be
finite, non-negative and fit the int64 picosecond clock (≈ 9.2·10⁶ s).

`SEL` is `OWNER:NAME`, both shell-style globs over the whole string (`*` any run, `?` one
character). Without a colon the whole text is the name pattern and the owner pattern is `*`; an
empty side means `*`. As a shorthand, an owner pattern without wildcards also matches every
owner that extends it by a dot, so `n1:` (with the colon — `n1` alone has no colon and is
therefore a *name* pattern, `*:n1`) selects all statistics of node `n1`'s modules and channels. Owners are `<node>.<module>` (`n1.proc`), `<node>.<module>.channel [k]` or a link
name. Examples: `--stats '*:*'` (everything), `--stats 'n1.proc:*'`, `--stats 'n1.*:*Delay*'`,
`--stats '*:Traffic Sink.End-to-End Delay (seconds)'`.

The same syntax selects rows in `netlab stats --filter`. A `--stats` selection that matches no
statistic is reported as a warning on stderr (it is almost always a typo) and the run continues;
an *empty* selection (`--stats ''`, `--stats ','`, a trailing comma) is a usage error for the
same reason — nothing is silently ignored.

The scenario's own statistic selections (`StatSelection` in the model) are applied first, by
`netmodel::instantiate` and with netmodel's own exact/`*`/owner-prefix rule; `--stats` adds to
them and is matched by the CLI after the network is attached, so a glob behaves the same way in
every option of the tool.

Progress lines look like `netlab: t=0.4s 40.0% events=1234` and are emitted after every
one-hundredth of the duration. They are produced by stepping the kernel at those simulation
times, which changes how the run is cut into parallel windows but not the order of a single
event, so a run with and without `--progress` writes the same run directory (the test asserts it,
for a short duration and for one at the end of the picosecond clock). Each line is composed in
full and written with one `write(2)`, so the lines of the parallel sweep's children cannot cut
each other in half.

## netlab batch

A seed sweep. The directory layout is fixed by the seed list alone — `<out>/seed-<N>` per seed
plus the index `<out>/sweep.json` — so it never depends on `--jobs` or on the order in which runs
finish. The printed table and `sweep.json` carry only per-seed facts for the same reason: a
sequential and a parallel sweep of the same seeds produce byte-identical output.

| Option | Meaning |
|---|---|
| `--seeds A,B,C` | explicit seed list, kept in this order (duplicates are refused, at most 100000) |
| `--seed-count N` | `N` consecutive seeds starting at `--seed-base` (1..100000) |
| `--seed-base B` | first seed for `--seed-count` (default 1) |
| `--jobs N` | run `N` seeds at a time in child processes, 1..256 (default 1) |
| `--out DIR` | sweep directory (required) |

plus `--scenario`, `--duration`, `--partitions`, `--threads`, `--stats`, `--trace`,
`--progress`, `--allow-missing-processes`, `--force`, `--wall-time`, `--format` as for `run`.
`--seed` is explicitly refused with a pointer to `--seeds`/`--seed-count`.

With `--jobs > 1` each seed runs in its own `fork()`ed process, so the runs share no state at
all; the parent reads each run's `meta.bin` back to build the table. A child that fails writes
its error message to `<out>/seed-<N>.error`, which the parent reads and deletes as it reaps the
child: the parent itself only has an exit status, and `sweep.json` has to carry the same message
it carries for `--jobs 1`. Nothing of that file survives the sweep, and it is never inside a run
directory. Progress lines of a parallel sweep are tagged (`netlab: seed=3 t=...`) because the
children share one stderr; each line is written with a single `write(2)`, so lines do not
interleave mid-line. `run_id` is the index of the seed in the sweep and is recorded in
`meta.bin`.

The exit code is 0 only if every run succeeded; otherwise it is the code of the first failing run
**in seed order**, and the failing seeds are marked in the table and in `sweep.json`. The code is
derived from the finished per-seed table, not accumulated while the runs are reaped, so it does
not depend on the order in which parallel runs happen to finish.

Aggregate a sweep with:

```
netlab stats --aggregate <out>/seed-*
```

## netlab stats

Prints what is in one or more run directories. Modes (mutually exclusive, default: scalars):

| Option | Meaning |
|---|---|
| *(default)* | the scalars: `owner, name, kind, value, count, min, max, mean, stddev` |
| `--vectors` | one row per sample series: count, first/last time, min, max, mean, stddev, complete |
| `--samples OWNER:NAME` | every sample of one series (exact names, no globs) |
| `--aggregate` | across the runs: `runs, mean, stddev, ci_lo, ci_hi, half_width, min, max` per scalar |
| `--meta` | the run metadata: `run_id`, `seed`, `config_hash`, `schema_version` |

| Option | Meaning |
|---|---|
| `--filter PAT` | only statistics matching `OWNER:NAME` (globs, repeatable, union) |
| `--level L` | confidence level for `--aggregate`, 0 < L < 1 (default 0.95) |
| `--allow-incomplete` | tolerate a damaged tail in `scalars.bin` instead of failing |
| `--verify` | recompute and check the CRC of every vector chunk that is read |
| `--format F` | `text` (default), `csv` or `json` |

`kind` is `f64`, `i64`, `summary` (count/min/max/mean/stddev of samples) or `histogram`. For a
summary record `value` is the mean; for a histogram it is `nan` and `count/min/max` describe the
histogram's total and edges. With several run directories a leading `run` column names the
directory, in command-line order.

`--aggregate` sorts the given run directories by their *resolved* path before summing (the sum
order would otherwise show in the last bits of the mean), so the aggregation of one set of runs is
bit-identical however they were spelled on the command line — `out/seed-4`, `./out/seed-4` and an
absolute spelling are one and the same run. For the same reason two spellings of one run
directory are a usage error (exit 2): one run is one observation, and counting it twice would
report a confidence interval of width zero. It takes the per-run value of each scalar (the last
write wins within a run, a summary contributes its mean, histograms are skipped), then reports
the mean, the unbiased sample standard deviation and the Student-t confidence interval
`mean ± t_{(1+L)/2, n-1} · s/√n`. A run whose `scalars.bin` has a damaged tail makes the
aggregation fail unless `--allow-incomplete`, so a partial run can never silently bias a
comparison.

An empty run-directory argument is a usage error too: `""` would resolve against the working
directory, and the tool takes no implicit input (design rule 1).

In `json` output numeric columns are JSON numbers and text columns are strings; an empty numeric
cell is `null`, and `nan`/`inf` become strings because JSON cannot express them.

## netlab dump / netlab pack

`dump` prints a `.nlm` as deterministic JSON; `pack` validates a JSON model and writes the
canonical binary `.nlm`. Both use the same codec as the `nlmdump`/`nlmpack` tools of the model
module, so a `dump` → `pack` round trip reproduces the original bytes exactly (tested).
`--indent N` (0..8) sets the JSON indentation; `--out FILE` writes to a file instead of stdout.

## netlab verify

Validates a model and reports every problem with the path of the offending field
(`node_models[1].modules[0].process_model`). Three layers are checked:

1. the file format (identifier, version, structural verification, nesting limits),
2. the semantic validation of `netlab::model` (names, references, types, ranges),
3. this build's registry: every process model a node model names must be registered **and** have
   a factory, every node must name a known node model.

Severity `error` means the model cannot be run; `warning` means it can, but something is missing
(for example a model with no scenario, which needs `--duration`). `--strict` makes warnings
fatal. Exit code 0 when there is no error (and, without `--strict`, whatever the warnings), 3
otherwise.

## netlab info

Lists what this build can simulate: `process_models`, `node_models`, `link_models`,
`statistics` (as declared by the registered process models) and `distributions` (the
`netlab::rng` table with **netlab's** parameter order, plus an `opnet` column naming the
reference tool's order wherever it differs — see the note below). `--what KIND` prints one section
(`all|processes|nodes|links|statistics|distributions`), `--format` chooses text/CSV/JSON, and
`--fsm MODEL` prints the FSM table of one process model as JSON. Registry problems (for example
a name registered twice by two modules) are printed as `problem:` lines, so a misconfigured build
is visible instead of silently losing a model.

The distribution table is `netlab::rng`'s own (documented in `sim/docs/rng.md`), and its
parameterisation deliberately differs from the reference tool's `op_dist_load` table in six
places: `normal(mean,stddev)` takes a standard deviation where OPNET's second argument is the
**variance**; `lognormal(mu,sigma)` takes the **underlying normal's** mean and standard deviation,
where OPNET's two arguments are the mean and variance **of the outcome**
`[corrected 2026-12-18, finding N1: this said lognormal differed from OPNET only by
standard-deviation-against-variance, like normal. It does not. The conversion is
normal_variance = log(1 + v / m^2), sigma = sqrt(normal_variance),
mu = log(m) - normal_variance / 2 (oms_dist_support.ex.c:1087-1103), and
oms_bkg_util.ex.c:447-449 passing (mean, stddev * stddev) of the outcome is what settles the
convention. The KP implemented THIS DOCUMENT's version rather than the reference's, so
lognormal(1, 1) had an outcome mean of 4.48169 instead of 1 and lognormal(0.01, 0.0001) was off by
a factor of 101. sim/modules/cli/src/builtins.cpp:122-123 had it right all along --
"op_dist_load takes (mean outcome, outcome variance)".]`; `gamma(shape,scale)`,
`erlang(k,scale)` and
`pareto(shape,scale)` have their two arguments in the opposite order (OPNET: `(scale, shape)`,
`(scale, shape)`, `(location, shape)`); and `triangular(lo,mode,hi)` takes three arguments where
OPNET's triangular is the symmetrical two-argument `(min, max)`. `weibull(shape,scale)`,
`uniform`, `uniform_int`, `exponential`, `constant`, `poisson`, `binomial`, `geometric` and
`bernoulli` agree. Seven of OPNET's predefined distributions have no netlab equivalent at all:
`chi_square`, `extreme` (Gumbel), `laplace`, `logistic`, `power function`, `rayleigh` and
`fast_normal`. A distribution string copied out of an OPNET model therefore has to be converted,
not pasted: it would otherwise sample a different distribution without any error. Each divergent
row says so in its `opnet` column, so `netlab info` warns on the spot and not only here. Whether
`rng` should switch to OPNET's argument order is an open question for the `rng` module, not for
the driver that prints its table.

## RUN DIRECTORY

```
<out>/meta.bin                 run id, seed, configuration hash, schema version
<out>/scalars.bin              every statistic's scalar summary
<out>/vectors/<owner>@<name>.bin   the requested sample series
<out>/manifest.json            the effective configuration of this run
<out>/trace.txt                only with --trace
```

`meta.bin`, `scalars.bin` and the vectors are the results module's formats (see
`sim/docs/results.md`). The *configuration hash* is a 64-bit FNV-1a over the canonical `.nlm`
bytes plus everything that can change a result: scenario, seed, duration and the statistic
selections. `--partitions` and `--threads` are deliberately **not** in it, because by the
kernel's contract they cannot change a result — so two runs that differ only in them share the
same `meta.bin`, and the whole run directory except `manifest.json` is bit-identical.

`manifest.json` is written by the CLI itself (as are `trace.txt` and, for a sweep,
`sweep.json`; everything else comes from the results module). It records the model path as given, the
model name and format version, the scenario, seed, duration, partition count, the thread count
the kernel really created (`threads`, which is `min(--threads, partitions)`) together with the
requested one (`threads_requested`), the configuration hash, the executed event count, the instantiated node/link/statistic counts, the
statistic selections and the `--trace` flag. It contains **no** timestamp, host name, user name,
process id or wall-clock duration, and it does **not** record the number of parallel windows: that
is a diagnostic of how the kernel cut the run into windows (stepping for `--progress` cuts more of
them) and not a property of the results.

A run refuses to write into a directory that already has files in it unless `--force` is given,
in which case the directory is removed first. That is what makes byte-identity a property of the
tool rather than of the reader: a run directory is never a mixture of two runs.

`--force` means *replace a netlab results directory*, not "remove whatever was typed". Before
anything is deleted the directory must pass all of these, or the command fails with exit code 5
and removes nothing:

* every entry in it is one netlab writes itself — `meta.bin`, `scalars.bin`, `manifest.json`,
  `trace.txt`, `vectors/` for a run directory, `sweep.json` and `seed-<N>` for a sweep directory,
* at least one of those entries is present, so that an unrelated directory is never mistaken for
  a results directory that is merely incomplete,
* it is not the working directory or an ancestor of it, and it does not contain the model file.

So `--out .`, `--out ..` and `--out <the directory the model lives in>` are refused with
`refusing to replace this directory with --force`. A stray file of your own inside a run
directory is refused too (it is named in the message); remove it by hand or choose another
`--out`. The checks run before the simulation, like the rest of the output-directory preparation.

A sweep adds `<out>/sweep.json`, whose fields are exactly `tool`, `sweep_version`, `model`,
`model_name`, `scenario`, `duration_ps`, `partitions`, `threads` and `runs`; each entry of `runs`
has `run_id`, `seed`, `dir`, `config_hash` and `status` (`ok`/`failed`, plus `error` with the
message when it failed), in sweep order. Two scoping details: `scenario` and `duration_ps` are
the *requested* values, so `scenario` is the empty string and `duration_ps` is `null` when they
come from the model (every run's own `manifest.json` names the effective ones); and `partitions`
and `threads` are recorded, so unlike a run directory the index does change when only the
schedule changes. It is byte-identical for any `--jobs` — including the per-seed error messages
of a failing sweep — but not across different `--partitions`/`--threads`, while the per-seed run
directories are bit-identical in both cases.

## EXIT CODES

| Code | Meaning |
|---|---|
| 0 | success |
| 1 | failure while doing the work (writing a file failed, a stream went bad) |
| 2 | usage error: unknown option, missing or invalid value, wrong number of arguments |
| 3 | the model file is missing, unreadable, malformed, semantically invalid, or names something this build cannot instantiate (an unregistered process model, a link with no free transceiver) |
| 4 | the network or the run itself failed: `attach` refused it (a statistic owner collision, a partitioning the kernel rejects) or a handler reported an error during the run |
| 5 | results could not be written or read (output directory, corrupt run directory) |

A batch returns 0 only when every run succeeded, else the code of the first failure.

## PLUGINS

The CLI contains no protocol knowledge. A module publishes its models by defining

```cpp
void netlab_register_ethernet(netlab::cli::Registry& r);   // netlab/cli/registry.hpp
```

and naming it in its own `CMakeLists.txt`:

```cmake
target_link_libraries(netlab_ethernet PUBLIC netlab_cli_registry)
set_property(GLOBAL APPEND PROPERTY NETLAB_CLI_PLUGINS
             "netlab_ethernet:netlab_register_ethernet")
```

At the end of CMake configuration (a deferred call in `sim/modules/cli/CMakeLists.txt`) the list
is sorted, a registration translation unit is generated and the named targets are linked into
`netlab_cli`. Sorting is what makes the order of registration, and therefore every listing and
every diagnostic, independent of CMake's directory traversal. A module links
`netlab_cli_registry` (the registry alone), never `netlab_cli`, so nothing in a protocol module
depends on the driver.

A registration carries a name, the registering module, a description, the attribute interface,
the statistics the model records, a `netmodel::ProcessFactory` and optionally a function
returning the FSM table as JSON. A registration without a factory is listed by `netlab info`,
reported by `netlab verify` and refused by `netlab run`.

The CLI itself registers three reference process models so that a model can be run end to end
before any protocol module exists: `builtin.source` (periodic source; attributes `start time`,
`interarrival time`, `packet size`, `packet count`), `builtin.forwarder` (attribute
`out stream`) and `builtin.sink`. They are reference and test models, not protocol models, and
their attribute interface is netlab's own, deliberately: the attributes are plain scalars with
lowercase names, not OPNET's `Start Time` / `Packet Interarrival Time` / `Packet Size` /
`Packet Format` / `Stop Time` with distribution-valued strings and `Start Time` defaulting to
10 s. The faithful counterpart of `simple_source` — those names, those types, those defaults —
is the FSM model `simple_source` in `netlab::process` (see `sim/docs/process.md`); giving the
reference models the OPNET names while they take a `double` where OPNET takes
`constant (1.0)` would claim a compatibility they do not have.

Their *statistic* names, on the other hand, are the real OPNET names on purpose
(`Traffic Source.Traffic Sent (packets/sec)`, `Traffic Sink.Traffic Received (packets/sec)`,
`Traffic Sink.End-to-End Delay (seconds)`): statistic names are the join key of the planned
comparison against the real tool, so they must match character for character. `builtin.sink`
records a deliberate subset of OPNET's sink: two statistics, local only, where the reference
model registers five (`Traffic Received` in bits, bits/sec, packets, packets/sec and the delay),
each local and global.

### Where an FSM process model plugs in

`netlab run` instantiates a model through `netmodel::instantiate`, which asks the registry for a
`netmodel::ProcessFactory` per module, i.e. for a `netmodel::ProcessBehaviour`. A protocol model
written on `netlab::process` (an `FsmDef` driven by `FsmEngine` through the `op_*` KP layer) is
*not* a `ProcessBehaviour`: it lives in a `process::Network` with its own kernel, objects,
streams, ICIs and statistics. The adapter that hosts a `process::ProcessorModule` inside a
`netmodel::ProcessBehaviour` — forwarding stream arrivals, self interrupts and statwires in one
direction and `op_pk_send` in the other — does not exist yet; it belongs to the
process/netmodel boundary, not to the CLI. `ProcessModelInfo::factory` is the seam it plugs
into: once that adapter exists, a protocol module registers
`factory = [](const ProcessSpec& s) { return make_fsm_behaviour(s, MyModel::table()); }` and
nothing in the CLI changes. Until then `netlab run` can instantiate only models whose modules
are registered with a `ProcessBehaviour` factory, and `netlab verify` says so per module.

## THE REFERENCE TOOL

`op_runsim` of OPNET Modeler 14.5 was studied for this module (notes in
`docs/opnet-study/01-architecture-and-tooling.md`; the Windows VM's command relay was not
answering during this work, so the observations are the earlier verified ones). What we took and
what we deliberately did differently:

* **Taken:** one uniform option table per program, printed by `--help`; a first-class `seed`;
  a `duration` default expressed in simulated seconds; the strict, reproducible event order;
  per-module random streams; the separation of "build the model → run → result files"; a thin
  front-end over libraries (`netlab` is a few lines over `netlab_cli`); the idea behind
  `etrace_dump`/`etrace_diff` (our `--trace` writes a deterministic event trace that `diff`
  compares directly).
* **Different:** progress reporting. `op_runsim`'s update messages are opt-in (preference
  `verbose_sim`, default FALSE), go to standard output every `update_interval` = 500 000
  *executed events*, and carry the elapsed **real** time and an events-per-second figure, so they
  are not reproducible. Ours are opt-in in the same way (`--progress`), but keyed to one
  hundredth of the simulated duration — which is what gives a usable idea of how much of the run
  is left — contain no wall-clock quantity at all, and go to stderr so stdout stays a clean
  result stream.
* **Dropped:** the implicit preference layers (`env_db`, `-ef` files, ~250 preferences, unknown
  `-name value` pairs silently becoming model attributes). Everything here is explicit and
  declared.
* **Added:** a built-in seed sweep. The reference tool has no sweep flag at all — its manual
  recommends a shell loop over `op_runsim` or the GUI's simulation sequence — while `netlab
  batch` sweeps with a deterministic layout and `netlab stats --aggregate` does the statistics
  that make a multi-seed comparison meaningful.
* **Different by design:** results of a parallel run. In the reference tool the parallel kernel
  is explicitly *not* bit-identical to the sequential one (`per_module_random_stream`,
  `fully_serialized_*_ids` differ). Here `--threads` and `--partitions` cannot change a single
  bit, which is a property the whole project is built on.

## TESTS (`netlab_cli_tests`)

* **Arguments:** both option forms, flags, `--`, `-h`, repeated options, unknown options, missing
  values, short options; strict `u64`/`u32`/`double`/duration/seed-list parsing (overflow,
  trailing junk, `inf`/`nan`, `0x10`, empty, a 20 000-seed list that must parse in linear time
  and a list over the 100000 bound); globs including a pathological all-wildcard
  pattern; statistic patterns; aligned help rendering.
* **Formatting:** shortest round-trip doubles (including a `strtod` round trip and a locale with
  a comma decimal separator), fixed-point, RFC 4180 CSV quoting, text tables without trailing
  spaces, JSON escaping, nesting, empty containers, non-finite numbers, unbalanced documents.
* **Registry:** sorted listings whatever the registration order, duplicate and empty names
  recorded as problems, factories reaching `netmodel`, kind fallbacks, the distribution table
  checked against `rng::PdfSpec`/`Distribution` with one probe per row (the probe set and the
  table must name the same distributions), the attribute helpers, and the demo plugin, which is
  linked only through `NETLAB_CLI_PLUGINS` and therefore fails these tests if discovery breaks.
* **Run, against the hand computation:** two stations, 1024-bit packets every 10 ms from `t=0`
  over a 1 Mbit/s link with 1 ms propagation delay, 1 s of simulated time ⇒ 101 sends,
  100 arrivals, end-to-end delay exactly `1024/10⁶ + 10⁻³ = 2.024 ms` for every packet; the same
  model over 0.5 s gives 100 received packets per second. Plus `--duration`/`--seed` overrides,
  running without `--out`, `--trace` (deterministic file), `--progress` (identical results),
  `--stats` (exactly the selected vector, 10 samples), `--trace`'s merge order ((time, node, seq),
  interleaved across nodes, each node's own records in sequence), `--force`, `--format json`, an unknown
  scenario, a missing process model with and without `--allow-missing-processes`, a topology
  netmodel cannot build (exit 3), a statistic owner collision caught in `attach` (exit 4), and
  an unusable `--out` reported in under two seconds for a ten-second run (the output directory is
  prepared before the simulation, not after it).
* **Determinism:** `--progress` with a duration of 9.2·10¹⁸ ps writes a run directory identical
  to the run without it (the step clock must not overflow); the same command twice ⇒ byte-identical directories (and the fixed file set is
  exactly `manifest.json`, `meta.bin`, `scalars.bin`, `trace.txt`); different seeds ⇒ different
  results and different hashes; a line of eight stations run with **1/2/4/8 partitions × 1/2/4/8
  threads** ⇒ every file except `manifest.json` bit-identical to the sequential reference, with
  each cell asserting the partition count the assignment used and the worker count the kernel
  really created (`min(partitions, threads)`), not the echo of the request;
  the manifest differs only in the recorded configuration and contains no timestamp-like field;
  a `.json` and a `.nlm` of one model give identical results and the same configuration hash.
  The model of that matrix has a link bit error rate, so the run really draws from the per-module
  random streams (the test asserts that bit errors were sampled and that some packets were hit) —
  a model without randomness would pass the matrix however the streams behaved under
  partitioning.
* **Batch:** per-seed directories and `sweep.json` in sweep order; seeds really change the
  results (a link BER makes the model random) and each seed is reproducible; `--jobs 4` is
  byte-identical to `--jobs 1`, including the printed table and `sweep.json`, for a succeeding
  *and* for a failing sweep (same per-seed error message, no leftover `seed-<N>.error`);
  `--seed-count` / `--seed-base`; a five-seed sweep aggregated against the hand-computed mean,
  unbiased standard deviation and `t_{0.975,4} = 2.776445105198631` interval; a failing run
  marked per seed with the sweep's exit code; the exit code taken from the first failure in seed
  order whatever order the results were recorded in; a child wait that survives a signal
  (`EINTR`); `sweep.json`'s exact field set, with the requested scenario/duration;
  `run --seeds` ≡ `batch`.
* **Stats:** golden files for the text, CSV and JSON scalar listings of a synthetic run
  directory (regenerate with `netlab_cli_tests "[.regen]"`); sorting independent of write order;
  filters; `--meta`; `--vectors` and `--samples` with exact values; several run directories;
  aggregation of three runs against the hand computation (`1, 2, 6` ⇒ mean 3, s = √7,
  `t_{0.975,2} = 4.302652729911275`); the same aggregation with the run directories in reverse
  order (identical output); the same five runs spelled with `.`/`..` segments and in another
  order (byte-identical output); one run directory given twice, and an empty run-directory
  argument (both exit 2); a single run (no interval); a damaged scalar tail with and without
  `--allow-incomplete`; the statistics of a real sweep.
* **Model commands:** `dump` → `pack` → byte-identical `.nlm` and the same JSON again;
  `--out`/`--indent`; a write that cannot be done (exit 1, not a model error); verify on a good
  model, on an unregistered process model (path reported),
  on a model with no scenario (`--strict`), on a corrupt file and on a JSON model whose node
  model does not exist; error paths of `dump`/`pack`.
* **Info:** all sections, `--what`, stable sorted listings, the `opnet` column of the
  distribution table in all three formats, the JSON shape, `--fsm` (including a
  model without a table), stray arguments, and a registry with duplicate registrations whose
  problems appear in the listing.
* **Arguments, continued:** that the owner-prefix shorthand needs its colon (`n1` parses to
  `*:n1`, `n1:` to `n1:*` and matches `n1.proc` but not `n10.proc`), so the documented example
  cannot drift from the code again.
* **The real binary:** exit codes 0/2/3/5 as documented, `--help` and `-h` for every subcommand
  (usage line and exit-code table on stdout, stderr empty), the top-level help, `version`,
  progress on stderr while the summary stays on stdout, and a full `pack → verify → batch →
  stats --aggregate` workflow.
* **Hostile input:** twenty refused option values (negative/overflowing seeds, `0x10`,
  negative/`nan`/`inf`/`1e300` durations, zero/huge partition and thread counts, duplicate seeds,
  empty statistic selections, `--seed` together with `--seeds`, an empty run directory); a 100 000-character option and a 2000-wildcard pattern; directories, `/dev/null`,
  empty and truncated files as model files at every entry point; a clobbered `meta.bin` and a
  deleted `scalars.bin`; `--out` pointing at a file; a deep output path; `--force` replacing a
  previous run directory (including its `trace.txt`) but refusing the working directory, an
  ancestor of it, the model's own directory, a run directory with a file of the user's in it and
  a directory that holds no results at all - for `run` and for `batch`; a valid model with
  nothing in it; a zero duration; repeated options; a 40-seed sweep with `--jobs 4`.
* **Documentation:** this file is checked against the code — every subcommand and every option
  of every subcommand must appear in it, and every exit code must be documented.

## KNOWN LIMITATIONS

* `--jobs > 1` uses `fork()`, so parallel sweeps are POSIX-only. The rest of the tool is
  portable C++23 (and the results format is little-endian by the results module's contract).
* The run summary prints `windows` (the number of parallel kernel windows). It is reproducible
  for one invocation but not comparable between runs that were stepped differently
  (`--progress`), which is exactly why it is not part of the run directory.
* `netlab info --fsm` only works for process models that supply an FSM-table function; the
  reference `builtin.*` models are plain behaviours and do not.
* There is no `--ef`-style overlay file for parameter sweeps over model attributes: a sweep
  varies the seed only. Attribute sweeps belong to the scenario/override layer of the model
  format and are not exposed by the CLI yet.
* `netlab stats --samples` loads one series at a time through the mapped reader; it prints every
  sample, so piping into a pager or a file is the sane use for long runs.
* `--trace` is written streaming (a k-way merge over the per-node traces into a 64 KiB buffer), so
  the driver adds nothing of the order of the trace itself. What remains is netmodel's own
  per-node record vectors, which hold the whole trace in memory until the run directory is
  written: measured peak RSS is about four times the size of `trace.txt` (it was about ten times
  when the CLI still materialised the merged vector and the whole document as one string). Making
  that O(nodes) too needs a streaming trace interface in netmodel.
