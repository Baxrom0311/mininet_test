# The run dialog and the results viewer

Status: built and tested, 2026-12-11, branch `sim/ui-run`. Directory `sim/ui/app/run`, library
`netlab_ui_run`, tests `netlab_ui_run_tests` (headless, `QT_QPA_PLATFORM=offscreen`).

This is the piece that turns the interface into something that can be used end to end: edit a
network, run it, look at what came out. It is written against the contract in
`sim/docs/ui-frame.md` sections 1 to 4 — one `frame::Editor`, one directory, one library, and no
access to the document except `model()`, `validity()` and `submit(command)`.

Two parts in one library:

| part | what it is | where |
|---|---|---|
| the run dialog | choose a scenario, say what the run needs, start it, watch it, stop it | `run_dialog.hpp`, `run_controller.hpp` |
| the results viewer | open what the run wrote, list the statistics, show one | `results_view.hpp`, `series.hpp`, `series_plot.hpp` |
| the tab that holds both | a `frame::Editor`: the viewer is its body, the dialog is a window it opens | `run_editor.hpp` |

## 1. The run dialog

### 1.1 Every edit it makes is a command, and there is no second copy of anything

The seed, the duration, the attribute overrides and the statistic selections are fields of
`model::Scenario`. The dialog **edits the document** through the commands in `sim/ui/core` and
reads everything back from `host().model()`; it keeps no copy of a scenario and no "pending" run
configuration. The consequences are the ones the command layer was built for: every edit is
undoable from the Edit menu, every edit is validated the moment it is made, and what the run uses
is what the file holds.

| the user changes | the command |
|---|---|
| seed | `ui::SetScenarioSeed` |
| duration | `ui::SetScenarioDuration` |
| an override added or removed | `ui::AddOverride`, `ui::DeleteOverride` |
| a statistic row's name, scope, mode or enabled flag | `ui::SetStatSelection` |
| a statistic row removed | `ui::DeleteStatSelection` ← added for this editor |
| a scenario added or removed | `ui::AddScenario`, `ui::DeleteScenario` ← added for this editor |

Section 5 says why those three had to be added. Two fields are **not** commands and are not
saved, because neither is a property of the experiment and the format has nowhere to put them:
the **thread count** (the contract's determinism rule says it cannot change what a run produces)
and the **results directory**.

Three smaller decisions inside that, each one load-bearing:

- **A value that is not a value is not an edit.** A seed that is not a whole number, a duration
  that is zero, negative or not finite: no command is submitted, the status line says so, and the
  field is put back to what the document holds. The same rule the attribute inspector follows
  (`ui-frame.md` 4), for the same reason — a widget must not be able to make a document
  unsaveable.
- **An override is typed against the attribute's declared kind**, not stored as text. The dialog
  offers the target's node-model or link-model attributes that are `promoted` and not `derived`,
  which is exactly what `model::validate`'s `check_assignment` accepts, and parses the text into a
  `model::Value` of the attribute's `ValueKind`. A compound or list attribute is not offered at
  all (section 9, item 2).
- **A value outside the attribute's declared range is refused, not clamped** — the opposite of
  what the inspector does, deliberately. A property-sheet cell has nowhere to put a complaint;
  this dialog has a status line. A scenario override quietly moved to the nearest legal value is a
  run that measures something the user did not ask for.
- **An edit that changes nothing is not submitted.** `ui::core` does not refuse one
  (`ui-core.md` 8.13): it would join the undo stack and mark the document modified. The dialog is
  rebuilt from the document after every notification, so without that comparison, visiting the
  dialog and pressing Return would produce an undo entry that does nothing.

### 1.2 The document is saved before a run, and the run does not start if it is not

`netlab run` reads a **file**. A document that is only in this process's memory is a document the
simulator cannot see, so a run of a model that is one edit behind would report numbers for a
network the user is not looking at — and nothing on screen would say so. That is the failure this
decision exists to prevent, and it is why saving is part of starting a run rather than a warning:

1. If the document has never been saved, or has been modified since it was, Run asks the **frame**
   to save it. Not this library: the frame's `File > Save` already handles Save As for a document
   with no path, the file dialog, and reporting an error — `MainWindow::do_save()` is exactly the
   right shape, and `main()` hands it over as `DocumentFile::save`.
2. If that returns false — the user cancelled the file dialog, or the model is invalid and
   `model::write_file` refused it — **the run does not start**, and the status line says the
   document has to be saved before it can be run.
3. The check is made again afterwards. A `save` that returns true but leaves the document modified
   (or still without a path) is treated as a failure too, because the question being asked is not
   "did a save happen" but "is the file on disk this document".

`DocumentHost` deliberately does not say where the document is — `ui-frame.md` section 1 is
explicit that an editor "never learns where one is" — and that rule is right for every editor that
only edits the model. A run is the exception, so the three facts it needs are **injected**:

```c++
struct DocumentFile {
    std::function<std::string()> path;      // "" = never saved
    std::function<bool()> modified;
    std::function<bool()> save;             // true = on disk and equal to memory afterwards
    std::string cannot_save_reason;
};
```

They are `std::function`s for the same reason `MainWindow`'s choosers are (`ui-frame.md` 5.1): a
headless test replaces them, and nothing in this library reaches a modal dialog by another route.
The default refuses with a sentence, so a run editor someone forgot to wire up says why instead of
running a file that is not there.

### 1.3 The process, and nothing blocking

The run is `ui::RunProcess` from `sim/ui/core` — `posix_spawn`, one pipe, a non-blocking read —
and this library adds one thing to it: a `QTimer` at **100 ms** that calls `poll()` and turns the
answer into two signals, `progressed()` and `finished()`. There is no thread here and no
`waitpid` in the event loop.

- The dialog is **non-modal** (`setModal(false)`, shown with `show()`). A simulation runs for
  minutes; a window that stopped the rest of the interface for that long would make the editor a
  thing you wait on. `QDialog::exec()` appears nowhere in this library.
- **Progress** comes from `ui::parse_progress_line`. Until the first progress line arrives the bar
  is a busy indicator rather than 0 %, because a bar sitting at zero because nothing has been
  reported yet looks exactly like a run stuck at zero per cent, and those are different things to
  a user deciding whether to cancel.
- **The transcript** is appended to, not re-set: the child's output is capped at
  `kMaxRunOutputBytes` (4 MiB) and the dialog tracks how much of it is on screen and how many
  bytes the driver has dropped out of the middle, so a four-megabyte string is not pushed into a
  `QPlainTextEdit` ten times a second.
- **Cancel** is `RunProcess::cancel()`: SIGTERM, then SIGKILL two seconds later, escalated from
  inside `poll()`. Cancelling does not end the run — the child decides when it goes — so
  `finished()` is emitted from the tick that reaps it, exactly like any other ending. **A run that
  ends after a cancel reports `Cancelled` whatever its exit status**, because a simulation killed
  mid-write may exit any way it likes and the user asked for it to stop.
- **The command line is shown**, built by `RunRequest::command_line()`, which is the same vector
  that is spawned. The duration travels in picoseconds (`200000000000ps`), so nothing is rounded
  between what the dialog shows and what the run does.

### 1.4 Where the results go

The default is `<model-directory>/<model-stem>.results/<scenario>/run-NNN`, with `NNN` the first
number that is not already there. A second run of the same scenario therefore never destroys the
first one's results, and "replace what is already there" (`--force`) stays something the user asks
for rather than the default. The field is editable; after a run finishes, the suggestion moves on
to the next free number.

`--force` is not dangerous even when it is ticked: the CLI refuses to replace a directory that is
not a netlab run or sweep directory, and says so (`sim/modules/cli/src/run.cpp`).

### 1.5 What the dialog does NOT pass

- **`--stats`.** The scenario's statistic selections travel in the saved document, and
  `netmodel::instantiate` already requests a vector for every enabled, non-`Disabled` selection
  (`instantiate.cpp`, "for (const auto& sel : sc->statistics)"). Passing `--stats` as well would
  record series the document does not ask for, and two runs of the same saved model would then
  differ by which window started them.
- **`--partitions`, `--trace`, `--seeds`.** A seed sweep is a different shape of job (one
  directory per seed) and belongs with a batch view; the partition count and the trace are
  diagnostics. `RunRequest::extra_args` is the way in for whoever needs them.

## 2. The results viewer

### 2.1 Reading the file

`results::RunReader::open(dir)`, which **maps** the vector files rather than parsing them; the
scalars are small and are parsed eagerly by the reader itself. Nothing here opens a results file
by hand. A reader exists, the validation harness uses it, and a second parser of the same bytes is
a second thing to get wrong. A damaged or truncated tail does not fail the open — the reader drops
it and says so — and the viewer shows the series anyway with the problem printed, because a run
that was killed halfway is exactly the run a user most wants to look at.

The list has one row per sample series and one per scalar record, with the owner and either the
sample count or the record's kind. Selecting a row loads it.

### 2.2 The five numbers, and why they come from the validation harness

`count`, `mean`, `min`, `max` and `sum` are **`netlab::validate::reduce` calls** —
`Reduction::Count`, `Mean`, `Min`, `Max` and `Sum` — the same function `netlab-validate` reduces a
captured series with (`sim/modules/validate/src/reduction.cpp`). Nothing in this library adds
numbers up by itself. That is the whole reason `netlab_ui_run` links `netlab_validate` and carries
its dependencies: a viewer with its own mean would be a second implementation of a mean, and the
first time it disagreed with a validation report by one part in 10^15 somebody would have to work
out which of the two was right.

They are printed with `validate::format_exact`, the shortest decimal that reads back as the
identical double, so the number in this window and the number in a report are the same bits rather
than two roundings.

`Count` and `Sum` are defined over a window with nothing in it; `mean`, `min` and `max` are not,
and `reduce` returns the reason rather than zero. An empty series therefore shows `count 0`,
`sum 0` and the sentence "no sample inside the measurement window" where the mean would be.

### 2.3 The window is half-open, and the viewer prints it

`validate::Window` is `[start, end)`: a sample at exactly `end` belongs to the next window. So
"the whole series" is `[first instant, last instant + 1 ps)` — one picosecond past the last
sample, or the last sample would be missing from every count and every sum the interface prints,
which is a difference of exactly one row between what a user counts on screen and what the numbers
say.

The window is on screen beside the numbers, in seconds and in picoseconds, because a reader who
wants to reproduce those five numbers with `netlab-validate` needs to know which window they came
from. The start and the end are **scanned** rather than taken from the two ends of the vector, so
a file whose series is not in time order still gets a window that covers every row the table
shows.

### 2.4 The row limit: 2 000 000 samples, said twice

`kMaxSeriesSamples` is **2 000 000**. It is one limit rather than two, because the table is
virtual: `QTableView` asks the model for the rows it is painting and no others, so the limit on
what is on screen is the limit on what is in memory. A sample is 16 bytes here (an int64
picosecond instant and a double), so the cap is 32 MB per statistic the user is looking at. The
file itself is mapped, not read; the limit is on the copy `validate::reduce` needs, because it
takes a `std::vector<Sample>` — which is what the validation harness hands it.

It is **a prefix, not a decimation**. A prefix is a series in its own right, so every number shown
is a number `netlab-validate` would report for the window shown, and the window shown is the
prefix's. A thinned-out series would make the mean of a sample of the samples look like the mean
of the statistic, which is the kind of number that ends up in a report.

It is visible in two places, and never silent:

- in the statistic's **row in the list**, before it is opened: `3184291 (first 2000000 shown)`, so
  a user choosing what to look at can see which series the limit will cut;
- **above the numbers**, once it is open: "This series has 3184291 samples and the viewer reads
  the first 2000000: the table, the plot and every number above are that prefix and nothing beyond
  it."

What it costs is measured in section 7.

### 2.5 The plot

A `QWidget` with a `paintEvent`. **No Qt Charts**: it is GPL v3, this project links Qt under
LGPL v3 and may not take a GPL component (`sim/CONTRACT.md`). It is the third thing the viewer
shows and the least important — the table and the summary are what have to be right — and it
reduces nothing.

- Fewer samples than pixel columns: a line through the points.
- More: one vertical segment per pixel column, from the smallest value in that column to the
  largest, so a spike one sample wide survives instead of being averaged away or skipped by a
  stride.
- A sample whose value is not finite is counted (`non_finite()`) and drawn nowhere: a NaN turned
  into a pixel coordinate is undefined behaviour in the widget rather than a wrong picture, and a
  model that wrote one is something the user has to be told about.
- A flat series is drawn down the middle and a single sample is a dot: dividing by a zero range is
  how a plot of a constant becomes a plot of nothing.

The plot and the table hold a **pointer** to the loaded series rather than a copy, and the viewer
detaches both (`set_series(nullptr)`) before the vector is replaced. It is the rule
`ui-core.md` 9.4 states for the model, applied to a series.

### 2.6 Scalars

A scalar record is not a series, so there is nothing to reduce. For a `summary` record the viewer
shows the run's own `results::SampleStat` — count, mean, min, max, sum — and **says that is what
they are** ("the run's own accumulator, not a reduction of samples") rather than dressing them up
as a reduction of samples it does not have. A histogram shows its total and its bin count; a plain
`f64` or `i64` record shows its value.

## 3. What happens to a run when the window closes

The decision is that **the run is owned by the editor, not by the dialog**, and it follows from
one observation: closing a window is not asking for a simulation to stop.

| what closes | what happens to the run |
|---|---|
| the run dialog (Close, or the window's close button) | nothing. The run goes on, the timer keeps polling, and reopening the dialog shows it again with Cancel still live. The tab's banner reports how it ended. |
| the tab / the editor | the run is killed and reaped. `RunProcess`'s destructor sends SIGKILL and waits, because a simulation still writing into a results directory that nothing is watching any more is worse than one that stops. |
| the application | the same thing, by the same destructor: the editor is a child of the window. |
| the document is replaced (`File > Open`, `File > New`) | the **results** are closed — the numbers on screen belong to the document that was just closed, and leaving them under a new document's name is the one thing a results viewer must not do. A run that is in flight is NOT stopped; it is a run of a file, and that file is still on disk. |

A run therefore cannot outlive the editor, and the project has no background-run story. That is
listed as a limit in section 9 rather than argued for: it is the conservative end, and the
alternative (a run that survives the window and is adopted again later) needs a way to find a run
directory's process, which nothing in this tree has.

## 4. What a user sees when something goes wrong

Every one of these is a line in the dialog's status area and none of them is a dialog box, which
is the frame's rule for the validity read-out (`ui-frame.md` 5) applied to the same kind of news:

| what | what it says |
|---|---|
| the document has no scenario | the Run button is disabled, and the scenario area says a run takes its duration and its seed from one |
| the simulator was not found | "the simulator was not found: type the path to the `netlab` binary"; the field is editable |
| the simulator path is wrong | "the run could not be started: could not start /x/netlab: No such file or directory" — `RunProcess::start`'s own sentence |
| the document was not saved | "the document has to be saved before it can be run, and it was not" |
| a command was refused | "<what> was refused: <EditError>", and the dialog puts its widgets back from the model |
| the run failed | "failed: exit code 3", with the child's own output in the transcript underneath |
| the run was cancelled | "cancelled", whatever the exit status was |

Where the simulator comes from, in order: `$NETLAB_SIM_EXE`, `netlab` beside the running
executable, `netlab` on `PATH` (resolved to an absolute path here, because `posix_spawn` does not
search `PATH`), and the place a development build tree puts it.

## 5. The commands added to `sim/ui/core`

Three, each because an edit this editor needs could not be expressed. They are in
`scenario_commands.hpp` with the rest of the scenario's commands, and each has the apply → revert
→ whole-model-compare-equal test the layer requires, plus its refusals:

1. **`AddScenario`**. `frame::new_document()` starts with **no scenario at all**, and `netlab run`
   takes the duration and the seed from one, so a brand-new document was a document that could
   never be run — and nothing anywhere in the interface could give it one. A duration of zero or
   less is `ValueInvalid`, as `SetScenarioDuration` already had it.
2. **`DeleteScenario`**. The counterpart, and the repair for a scenario added by mistake. It keeps
   the whole record, so the overrides and the statistic selections come back in the positions they
   held. Nothing in the model refers to a scenario by name, so unlike `DeleteNode` it cascades
   nowhere.
3. **`DeleteStatSelection`**. `SetStatSelection` can disable a selection two different ways — a
   `Disabled` mode, or `enabled = false` — and remove it neither, so a scope typed wrong stayed in
   the saved document for good.

`netlab_ui_core_tests` went from 125 cases / 6658 assertions to **128 / 6728**.

## 6. Tests

`netlab_ui_run_tests`, Catch2 with its own `main()` (a `QApplication` has to exist before the
first widget), `QT_QPA_PLATFORM=offscreen` on the ctest test and defaulted in the binary.
**22 test cases, 985 assertions**, measured by running the binary.

They are driven by **posting real Qt events** — `tests/qt_events.hpp` has `click`, `click_at`,
`press_key` and `type_into`, built from `QMouseEvent` and `QKeyEvent` — and not by calling slots.
The difference is not pedantry: a slot called directly skips the widget's own state machine, so a
disabled button still "works", a `QLineEdit` never emits `editingFinished`, and a connection that
was never made passes every assertion. `click()` refuses a widget that is disabled or hidden, for
that reason. (Qt Test would be the obvious tool and is deliberately not used: this project's one
Qt dependency is Qt 6 **Widgets**, and adding a second Qt module for a test's convenience is a
dependency decision that is not a test's to make.)

Nothing here is mocked. The results files are written by `results::RunWriter`, the class the
simulator writes its results with; the model is built with `model::ModelBuilder` and run by the
`netlab` binary of this build, reached through `NETLAB_UI_RUN_SIM_EXE` exactly as
`netlab_ui_core_tests` does it.

What they cover:

- `test_series.cpp`: the five numbers against arithmetic done by hand, against
  `results::VectorReader::summary()` (an independent implementation inside the results module),
  and against `validate::reduce` called directly; the half-open window holding the last sample;
  an empty series; a statistic the run does not have; the row limit as a prefix, with the mean of
  the prefix differing from the mean of the whole series; a NaN sample reducing to a NaN sum as
  the harness would report it; and the `[scale]` measurement of section 7.
- `test_results_view.cpp`: a run directory listed and one series of it shown by **clicking its
  row**, with the five labels compared as strings; the sample table's cells; the plot's
  description; a scalar row; a directory that is not a run directory, including that a run which
  WAS open is closed rather than left showing its numbers under the new name; the row limit
  visible in the row and above the table; and a one-sample, a flat and an all-NaN series, each of
  which is also repainted.
- `test_run_dialog.cpp`: a document with no scenario, and one made from the dialog; the seed and
  the duration through their commands, with undo, with text that is not a number, and with the
  value that is already there submitting nothing; the statistic table's add, mode, enable and
  remove; an override typed against an `Int`, a `Bool` and a refusal, with the derived and
  unpromoted attributes not offered at all; the command line; a run that does not start because
  the document was not saved; **a real run**, saved first, watched from the timer, with its
  results opened in the viewer and the scenario's statistic in them; **a real cancel**; the dialog
  closed while a run is going; a simulator that is not there; and the document replaced under the
  editor. The last case builds a real `frame::MainWindow`, adds the editor to it, and checks the
  tab, the menu, `File > Save` as the dialog's save path and `File > Open` dropping the results.

One defect was found by the sanitizers on the **first** run of this directory's tests, and it is
the kind that no amount of reading finds: `~QDialog` hides the window, hiding the active window
moves the keyboard focus off the `QLineEdit` that had it, and a `QLineEdit` losing focus emits
`editingFinished` — at `RunDialog::commit_seed`, whose object is by then no longer a `RunDialog`.
UBSan reported it as a dynamic-type cache miss. `~RunDialog` now drops its children's connections
to itself, and the comment on it says why it cannot be defaulted.

## 7. What was measured, and on which build

Everything below was run on the project server (32 cores, shared with other agents) on
2026-12-11. The two builds differ by about thirty times and both are given, because the
development build is unoptimised with ASan and UBSan on and an interface ships optimised:

- **development**: GCC 15, `-DNETLAB_BUILD_UI=ON`, ASan+UBSan, `-Wall -Wextra -Wpedantic -Wshadow
  -Wconversion -Werror`, no `-O` flag (`sim/build-run`).
- **optimised**: the same tree with `-DNETLAB_SANITIZE=OFF -DCMAKE_CXX_FLAGS=-O2`
  (`sim/build-run-opt`).

### 7.1 Opening a results file with a long series

A series of **2 500 000 samples** written with `results::RunWriter`, opened and summarised, which
is the case the row limit exists for (`tests/test_series.cpp`, tagged `[scale]`):

| step | development | optimised |
|---|---|---|
| write the file (the fixture, not the viewer) | 583 ms | 41 ms |
| `RunReader::open` — map the file and index its chunks | **0.4 ms** | **0.2 ms** |
| read the first 2 000 000 samples into memory | 275 ms | 9 ms |
| the five reductions over them | 296 ms | 9 ms |
| **opening a statistic, total** | **≈ 570 ms** | **≈ 19 ms** |

Each figure is the median of three runs on a loaded machine; the slowest of the three was about
40 % worse in both builds, which is the noise another agent's build makes, not a measurement.

The shape of that is the point. Opening the run directory is free — the file is mapped, and what
is indexed is the chunk headers — so the list of statistics appears immediately however large the
file is. What costs anything is **looking at one statistic**: one copy into a
`std::vector<Sample>` (32 MB at the limit) and five passes over it. At the limit that is about a
sixtieth of a second in a shipped build, and about half a second in the sanitized one, which is
also the figure to remember when a reviewer finds the development build slow.

Nothing is paid per row displayed: the table is virtual.

### 7.2 The test suites

| | development (GCC) | optimised (GCC) | development (Clang) |
|---|---|---|---|
| `netlab_ui_run_tests` (22 cases, 985 assertions, 4 real simulations) | **5.3 s** | **1.2 s** | 3.7 s |
| `netlab_ui_frame_tests` | 47.6 s | — | 33.5 s |
| `netlab_ui_core_tests` (128 cases, 6728 assertions) | 32 s | — | 31 s |

Run through `ctest -R netlab_ui` in both compilers' build directories: 3 of 3 passed in each. The
frame's and the core's suites were re-run because this branch touches both — `main.cpp` to put the
editor in the application, and `sim/ui/core` for the three commands.

`netlab_ui_run_tests` was run **20 times consecutively**, plus `--order decl` and `--order rand`
twice: no failure and no flake. It is leak-free under LeakSanitizer, which is on in the
development build — every widget here is either on the stack or parented.

### 7.3 By hand, against a real model and a real run

A two-station model (`builtin.source` → simplex point-to-point link → `builtin.sink`, 0.2 s,
seed 7) packed with `netlab pack`, run with `netlab run --progress`: 1182 events, 39 statistics,
and the scenario's one statistic selection produced a 194-sample series.

- `netlab-studio --version` prints `NetLab 0.1` and exits 0; with that model it opens the document
  and stays up (offscreen, 10 s), with the Run tab beside the Outline tab.
- The tab and the dialog were **rendered to PNGs once and looked at**, with a throwaway program
  kept out of the repository (the same method `ui-frame.md` 6.1 item 11 describes). That render is
  how the following are known: the statistic list shows the run's 39 statistics with their owners,
  `Traffic Sink.Traffic Received (packets/sec)` on `n1.proc` summarises to count 194, mean 1,
  min 1, max 1, sum 194 over `[0.002024, 0.199656) s = [2024000000, 199656000001) ps`, the plot
  draws the flat series between its two value labels, and the sample table's first row is
  `0 | 2024000000 | 0.0020239999999999998 | 1`.
- Three things the render fixed, which no assertion would have caught: the statistic list's owner
  and sample columns were off the edge (the columns now size to their contents and the splitter
  starts at 480/720), the sample table's second column elided its own number, and the duration
  field showed `0.19999999999999998` for a 0.2 s scenario — it now prints 15 significant digits
  (`0.2`) with the exact picosecond count on the line underneath, which is the number that cannot
  be rounded.
- What is still NOT known is anything about a real display or a real pointer: everything here ran
  under `QT_QPA_PLATFORM=offscreen`.

### 7.4 What was not run

- **Clang 21** was run, and is in 7.2 rather than here: same options, separate build directory,
  all three UI suites pass. It earned its keep immediately — one test case was written with the
  most vexing parse (`FrameHost host(ui::Document(f()))`), which GCC 15 accepted as a variable and
  Clang refused as a function declaration.
- **TSAN** is not applicable: this library starts no thread. The one concurrency it has is a child
  process, and the editor's timer is on the GUI thread.
- The **whole** `ctest` suite was not re-run from this branch; the two long validation gates
  (`netlab_validate_suite`, `netlab_validate_case_eth_coax_collisions`) take about 40 minutes
  between them and nothing here touches a module they cover. What was run is in 7.2, plus
  `netlab_ui_core_tests` and `netlab_ui_frame_tests` under `-DNETLAB_BUILD_UI=ON`.

## 8. Clean room

`sim/CONTRACT.md` governs. Nothing in this directory is traced, transcribed or copied from the
reference product: no screenshot was consulted, no dialog is reproduced, no menu text is
transcribed, no icon exists. The names are ours (`RunDialog`, `RunController`, `ResultsView`,
`SeriesPlot`, `SeriesTableModel`, `DocumentFile`), the statistic names that appear in the tests
are our own models' (`builtin.source`, `builtin.sink`), and no symbol of the reference product's
API appears anywhere.

Qt 6 Widgets under LGPL v3, dynamically linked against the system Qt, not vendored, nothing of its
source copied here. **No Qt Charts** (GPL v3), no QML, no Quick, no WebEngine, and no Qt Test.

## 9. What is NOT done

1. **No seed sweep.** `netlab run --seeds` and `netlab batch` run one simulation per seed into one
   directory each, which is how a validation case is built and how a user gets a confidence
   interval. The dialog runs one simulation. Aggregating several runs is `results::aggregate`,
   which this viewer does not call at all — it shows one run.
2. **An override of a compound or list attribute cannot be typed here.** They have no one-line
   text form, and inventing one would be inventing a value syntax the rest of the interface does
   not have. The attribute inspector already edits nested values through `ui::SetAttr`; an
   override wants the same tree, which means the inspector pointed at an `Override::value` — a
   change to the inspector, in the frame.
3. **No global override.** `model::TargetKind::Global` exists and `ui::AddOverride` carries it;
   the dialog offers nodes and links only, because a global attribute has no object to pick it
   from and no schema the dialog can type it against.
4. **No statistic discovery.** The dialog's statistic rows are free text (scope and name), as
   `ui::SetStatSelection` is. The list of statistics a model actually registers comes from the
   engine's registry — it is what `netlab info` prints and what the results viewer lists after a
   run — and nothing offers it as a choice when the selection is being made. `ui-core.md` 8.9 has
   the same gap. Offering the previous run's statistic names in a completer is the obvious first
   step.
5. **The viewer shows one statistic at a time, and one run.** No two series on one plot, no
   comparison of two runs, no export of the table to CSV (`netlab stats` does that from the
   command line).
6. **No bucketing, no windowing in the viewer.** The summary is over the whole loaded series. A
   validation case reduces over a measurement window that discards a warm-up, and the two numbers
   will differ for that reason — the viewer prints its window so that the difference is visible,
   but it cannot be asked for another one. A warm-up field reducing over `[warmup, end)` is a
   small addition and the obvious next one.
7. **The row limit cannot be raised from the interface.** It is a constant; a user with a
   10-million-sample series sees the first 2 000 000 and is told so, and has no way to ask for
   more. Raising it is a build, not a setting.
8. **A run cannot outlive the editor** (section 3), and there is no way to attach to a run started
   outside the interface.
9. **Nothing remembers anything between sessions**: not the simulator's path, not the last results
   directory, not the thread count. The frame has no settings store (`ui-frame.md` 8 item 8).
10. **The results directory is not offered as a file dialog from the dialog itself** — it is a text
    field there. `Open results...` on the tab does use a real directory chooser.
11. **`RunProgress::events` is shown and the per-cent drives the bar; the estimated time remaining
    is not computed.** The run reports simulated time, not wall-clock, and turning one into the
    other needs a model of how the rate changes through a run.
12. **The plot has no axes beyond its two end labels, no zoom, no hover read-out, and no way to
    pick a sample from it.** The table is where a value is read exactly, and the plot says so by
    being next to it.
