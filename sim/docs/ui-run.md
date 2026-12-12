# The run dialog and the results viewer

Status: built and tested, 2026-12-11, branch `sim/ui-run`; reviewed for cost and lifetime on the
same day on `sim/ui-run-review-cost`, which found six defects and fixed them. Directory
`sim/ui/app/run`, library `netlab_ui_run`, tests `netlab_ui_run_tests` (headless,
`QT_QPA_PLATFORM=offscreen`).

**Section 7.4 is the review's own section** and is the thing to read first if the question is what
this piece costs on a document the size of a campus model: it was 875 ms per edit and essentially
quadratic in the document, it leaked 800 combo boxes and 25 MB per edit-undo-redo-reload cycle,
one pixel of a resize drag cost a pass over the whole series, and the dialog's destructor ran
against a controller that had already gone - which is a segmentation fault in an optimised build
and invisible to ASan in the development one.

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
| a statistic row's mode or enabled flag, and a new row's scope and name | `ui::SetStatSelection` |
| a statistic row removed | `ui::DeleteStatSelection` ← added for this editor |
| a scenario added or removed | `ui::AddScenario`, `ui::DeleteScenario` ← added for this editor |

An existing row's **scope and name are read-only cells**, and that is the entry for them in the
table above being narrower than it looks: `SetStatSelection` is keyed by the (scope, name) pair,
so there is no command that renames one — rewriting a scope would insert a second row rather than
move the first. A row typed wrong is removed and typed again, which is exactly why
`DeleteStatSelection` was added (section 5, item 3).

Section 5 says why those three had to be added. Two fields are **not** commands and are not
saved, because neither is a property of the experiment and the format has nowhere to put them:
the **thread count** (the contract's determinism rule says it cannot change what a run produces)
and the **results directory**.

Three smaller decisions inside that, each one load-bearing:

- **A value that is not a value is not an edit.** A seed that is not a whole number, a duration
  that is zero, negative or not finite: no command is submitted, the status line says so, and the
  field is put back to what the document holds. The same rule the attribute inspector follows
  (`ui-frame.md` 4), for the same reason — a widget must not be able to make a document
  unsaveable. A duration **smaller than one picosecond** is in this class and was missed at
  first: time is an int64 picosecond count, `SimTime::from_seconds` rounds to the nearest one, so
  `1e-13` is a positive number of seconds and no simulated time at all. It is now reported here —
  "less than one picosecond, which is the shortest a run can be" — rather than reaching
  `SetScenarioDuration`, which refused it in the format's own words and left `1e-13` on screen
  over a document holding 0.2 s.
- **The widget always shows what the document holds**, which is the other half of the rule above
  and the half that is easy to leave out. There are three ways a field or a check box can end up
  showing something the document does not hold, and all three are closed:
  a **refused** command (no notification is sent, `ui-frame.md` 2, so the dialog rebuilds itself
  from the model and says what was refused); an edit that was **not submitted because it would
  change nothing** (`"007"` for a seed of 7, `"0.2000"` for 0.2 s — the field still goes back, as
  `ui-frame.md` 4 requires of the inspector); and a **check box in the statistic table**, which
  carries its own state the moment it is clicked and is therefore already showing an edit by the
  time the command is refused. A `.nlm` another tool wrote is where the last of those bites: a
  statistic selection whose name is empty is one `model::validate` reports and every command that
  takes a name refuses.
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
  dialog and pressing Return would produce an undo entry that does nothing. This holds for the
  **statistic table** as well, which it did not at first: `SetStatSelection` inserts *or*
  overwrites, so `Record this` on a row the scenario already holds exactly was an accepted
  command — a modified document and an undo entry that undoes nothing. The whole
  `model::StatSelection` is compared, so a row that differs in its mode or its enabled flag is
  still an edit.
- **Return commits the field it was typed in, and activates no button.** A `QLineEdit` does not
  consume Return: it emits `editingFinished` and then *ignores* the key, which Qt propagates up
  to the window, where `QDialog::keyPressEvent` clicks the dialog's **default** button. Every
  `QPushButton` under a `QDialog` is `autoDefault` and the first one built becomes that default on
  its own, so there is always one unless it is taken away. With `Run` made the default (it was),
  finishing a number in the seed field *saved the document to disk and started a simulation*;
  with `Run` alone no longer the default, Return reached `Add scenario` and submitted a command
  carrying a name out of a field the user was not typing in. Neither is what the user did, and
  the first of them is the one gesture in this dialog that no undo takes back. The constructor
  now clears `default` and `autoDefault` on **every** button in the dialog; a button is activated
  by clicking it, or by Space while it has the keyboard focus. This was found by a test and the
  second half of it by that test's first failure — not by reading.
- **A widget that would come out the same is not rebuilt.** The frame calls `document_changed` on
  every editor after EVERY accepted edit (`ui-frame.md` 3.1), and three of this dialog's widgets
  are as big as the document: the statistic table (a row, with a combo box in it, per
  `StatSelection`), the override target combo (every node and every link, by name) and the
  attribute combo (every promoted attribute of the chosen object). Each one is now compared
  against a copy of what it was last built from and left alone when the answer has not moved; the
  statistic table updates the rows that differ rather than all of them. This is not an
  optimisation of a corner - on a 2000-node model with a selection per node, rebuilding them cost
  **875 ms per edit in the development build and 772 ms optimised**, and the cost per object was
  still climbing with the size of the document. Section 7.5 has the figures and
  `tests/test_cost.cpp` is what keeps them honest.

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

**A suggestion that has gone stale is replaced; a path the user typed is not.** The suggestion
carries the *scenario's* name and the *model file's* own stem, so it stops being the right
suggestion the moment either of those moves — and it only ever used to be filled in when the
field was empty. Choosing another scenario, or opening another document, therefore left a path on
screen, and in the command line, naming a scenario the run would not be of or a model that was no
longer open; the run would have written its results into another scenario's directory. The dialog
now remembers the path it last suggested, which is the only thing that tells the two cases apart:
the field cannot say where its own text came from. What it replaces is a path equal to that
suggestion (or an empty field); anything else is the user's and is left alone.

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

There is one case where even `count` and `sum` are unknown, and `SeriesSummary::counted` is what
says so: a window `reduce` will not accept at all. The viewer never reduces over one — see 2.3 —
and prints the reason in all five places rather than a `count` of 0 beside a table with rows in
it, which would be the window's own invention rather than the file's.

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

**A window no picosecond count can express is asked about before `reduce` is called**
(`window_is_representable`). `Window::length_s()` is `(end - start).seconds()`, an int64
subtraction, and `reduce` computes it for every reduction including `Count`; a results file whose
first and last instants are more than `INT64_MAX` picoseconds apart therefore made that
subtraction overflow — undefined behaviour, not a large number. Measured: UBSan reports it inside
`SimTime::operator-`, and a second time inside `SeriesPlot::rebuild`, on a run directory written
with instants `INT64_MIN + 1` and `INT64_MAX`. Only a damaged or hand-made file reaches it (106
days of simulated time separate those two ends) and a damaged file is one this viewer promises to
show, so the viewer now says "the file is damaged" in place of the five numbers and shows the
table and the plot anyway. The plot's own span and column index are computed in **doubles** and
the fraction is clamped to `[0, 1]` before it becomes an index, for the same reason the NaN rule
above exists: a coordinate out of range is undefined behaviour in the widget rather than a wrong
picture. `validate::Window::length_s` itself is unchanged — it belongs to another module, and the
overflow is reported there as an open item rather than fixed from here.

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
  a user choosing what to look at can see which series the limit will cut. That column is headed
  **Rows**, not "Samples", because a series carries its opening row as well as its samples and a
  registered-but-never-written statistic is one row and no samples at all
  (`netlab/results/series_bounds.hpp`);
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
- **The pass over the samples happens once, not on every resize.** The envelope a column needs
  depends on how many columns there are, so a plot that bucketed straight from the samples
  re-walked the whole series for every pixel the widget's width changed by - 75 ms per step at
  400 000 samples in the development build, which is a window that cannot be dragged. The samples
  are reduced once into `kEnvelopeBuckets` (4096) buckets, and a width change re-projects those.
  The cost of a resize step is then independent of the series: 1.0 ms rather than 75 ms (7.4).
  What it costs in fidelity is at most one bucket of horizontal position, and 4096 buckets across
  a plot a few hundred pixels wide is less than a pixel, so the extremes a column shows are still
  the real extremes of the samples in it - which is the whole point of drawing an envelope.
- A row whose value is not finite is counted (`non_finite()`) and drawn nowhere: a NaN turned
  into a pixel coordinate is undefined behaviour in the widget rather than a wrong picture, and a
  model that wrote one is something the user has to be told about. The part of that count which is
  **expected** is counted apart as `no_value()`: every object-attached statistic opens its series
  with one row carrying no value when it has none at the run's start (the reference's `Undefined`,
  `netlab/results/series_bounds.hpp`), so the description says "1 row(s) carry no value" for it and
  reserves "not finite and not drawn" for the rows a model really did break. A series of nothing but
  such rows - registered, never written - reads "no sample: every row carries no value" rather than
  "no finite sample to draw", because the file is not damaged.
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
| the document is replaced (`File > Open`, `File > New`) | the **results** are closed — the numbers on screen belong to the document that was just closed, and leaving them under a new document's name is the one thing a results viewer must not do. A run that is in flight is NOT stopped; it is a run of a file, and that file is still on disk. **It is also not opened when it ends**: see below. |

Closing the viewer at the moment of the reload is not enough on its own, and that was a defect
until the cost review found it. A run that was still going when the document was replaced goes on
to finish and write a complete results directory, and the editor used to open it — so the numbers
appeared in the viewer a minute after the reload, under the new document's name, which is exactly
the thing the table above says must not happen. The editor now remembers that the run outlived its
document, reports where the results are in the tab's banner ("It was a run of the document that has
since been closed…") and does not open them. `tests/test_cost.cpp` drives it with a real
simulation, a real `File > Open` while it runs, and then opens the directory by hand to show that
it really is one the viewer would have shown.

`~RunEditor` deletes the dialog itself rather than leaving it to Qt, and that is a lifetime fix
rather than tidiness. `~RunDialog` has a body that drops its connections to the run controller;
the controller is a **member** of the editor and the dialog is a Qt **child** of it, so Qt deleted
the dialog in `~QObject` — after every member had gone — and the dialog's destructor then called
`QObject::disconnect` on a `RunController` whose `QObjectPrivate` had already been freed. In the
development build with ASan that is invisible (a use-after-destruction of a sub-object inside an
allocation that is still live is not something ASan can see, and the suite passed); **in the
optimised build with the sanitizers off it is a segmentation fault**, reproduced with a backtrace
through `QObjectData::dynamicMetaObject` → `QObject::disconnect` → `RunDialog::~RunDialog` →
`QObjectPrivate::deleteChildren`. The test asserts the destruction ORDER, because that is the
defect; waiting for a sanitizer to report the consequence is what let it through the first time.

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
| the simulator was not found | "the simulator was not found: type the path to the `netlab` binary"; the field is editable, and the Run button **follows it** — enabled as soon as there is a path in it, disabled again if it is emptied. That it did not was a defect: the dialog that opens with no simulator found is exactly the one whose remedy is to type the path, and `refresh_run_state` was called from everything except the field that decides it |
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
**46 test cases, 9823 assertions**, measured by running the binary on the merged
tree. 22 cases and 985 assertions as first written; the correctness review added
`tests/test_review_fidelity.cpp` (section 10) and the cost review added
`tests/test_cost.cpp` with `tests/cost_fixture.hpp` (section 7.4) - ten of its cases tagged
`[cost]`, which measure, and three untagged, which are about what happens when something
goes wrong. Both are in the ordinary run rather than behind a tag filter, because a
measurement nobody runs is a measurement that stops being true.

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
  the prefix differing from the mean of the whole series; a no-value row being loaded as a ROW but
  not counted as a sample while an infinity is counted and poisons the sum, both exactly as the
  harness reports them because it is the same `reduce`; and the `[scale]` measurement of section 7.
- `test_results_view.cpp`: a run directory listed and one series of it shown by **clicking its
  row**, with the five labels compared as strings; the sample table's cells; the plot's
  description; a scalar row; a directory that is not a run directory, including that a run which
  WAS open is closed rather than left showing its numbers under the new name; the row limit
  visible in the row and above the table; and a one-sample, a flat, an all-no-value and an
  infinity-carrying series, each of which is also repainted.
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
- `test_review_fidelity.cpp`: section 10. Each of its cases failed before the change beside it.

- `test_cost.cpp`: section 7.4. One notification, one click, one undo and one scope change on a
  2000-node document; where that cost is, dimension by dimension; whether the cost per object
  grows with the document, with the statistic selection or with the size of the schema; the
  statistic list of a run against the number of series in it; one pixel of a resize drag of the
  plot against one repaint at the same size; a hundred open-edit-undo-redo-reload cycles against
  resident size and against the number of combo boxes left behind; a run that outlives the
  document it was of; a 100 000-deep subnet chain; the two things this dialog can set that the
  document does not carry, against byte-identical results; and the destruction order of the
  dialog and the controller.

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
  -Wconversion -Werror`, no `-O` flag (`sim/build-run`; the cost review's copy is
  `sim/build-cost`).
- **optimised**: the same tree with `-DNETLAB_SANITIZE=OFF -DCMAKE_CXX_FLAGS=-O2`
  (`sim/build-run-opt`; the review's copy is `sim/build-cost-opt`).

**The "about thirty times" rule does not hold for everything in this piece, and 7.5 is why.**
The ratio holds for work this project's own code does over data - reading samples and reducing
them (7.1) - but most of what an interaction here costs happens inside Qt, which is the same
optimised shared library in both builds. One notification of an edit on a campus document cost
875 ms in the development build and 772 ms optimised: a ratio of 1.1, not 30. A reviewer who
divides a development figure by thirty to guess what a user will see will be wrong by that much.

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
| `netlab_ui_run_tests` (22 cases, 985 assertions, 4 real simulations asked for - and, before the correctness review of section 10, several more that nobody asked for) | **5.3 s** | **1.2 s** | 3.7 s |
| the same, with the cost suite (35 cases, 9323 assertions, 7 real simulations) | **21.3 s** | **8.0 s** | 18.8 s |
| `netlab_ui_frame_tests` | 47.6 s (44.2 s) | — | 33.5 s (31.5 s) |
| `netlab_ui_core_tests` (128 cases, 6728 assertions) | 32 s (27.3 s) | — | 31 s (19.3 s) |

Run through `ctest -R netlab_ui` in both compilers' build directories: 3 of 3 passed in each,
both before the cost review and after it (the figures in brackets are the review's own run, in
`sim/build-cost` and `sim/build-cost-clang`). The frame's and the core's suites were re-run
because this branch touches both — `main.cpp` to put the editor in the application, and
`sim/ui/core` for the three commands; the cost review touches neither and re-ran them anyway.

**Re-measured after the review of section 10**, in its own clean build directories on the same
machine, `ctest -R netlab_ui` again, 3 of 3 passed with each compiler:

| | development (GCC 15) | development (Clang 21) |
|---|---|---|
| `netlab_ui_run_tests` (33 cases, 1477 assertions) | **4.9 s** | **3.8 s** |
| `netlab_ui_frame_tests` | 44.1 s | 31.3 s |
| `netlab_ui_core_tests` (128 cases, 6728 assertions) | 27.3 s | 19.3 s |

Both builds are warning-free at `-Wall -Wextra -Wpedantic -Wshadow -Wconversion -Werror`; the GCC
one carries ASan and UBSan, and the suite produces no sanitizer output (which is an assertion in
its own right for section 10's item 7 — that case *was* two UBSan reports). The **optimised**
column was not re-run after the review: nothing in it changed the shape of any loop, and the only
new work on the hot path is one comparison per statistic row.

`netlab_ui_run_tests` was also run six more times in the GCC development build — five with
`--order rand` and one with `--order decl`, 32 cases / 1466 assertions each without the `[scale]`
tag — with no failure and no flake, and `netlab-studio --version` still prints `NetLab 0.1` and
exits 0.

`netlab_ui_run_tests` was run **20 times consecutively**, plus `--order decl` and `--order rand`
twice: no failure and no flake. With the cost suite added: 8 consecutive runs plus both orders,
no failure — and one of the review's own assertions was found flaky before that and rewritten
(7.5). It is leak-free under LeakSanitizer, which is on in the development build — every widget
here is either on the stack or parented. **LeakSanitizer did not catch the widget leak of 7.4**,
and could not have: those 80 000 combo boxes are parented to a `QTableWidget` that is parented to
the dialog, so they are reachable at exit and are freed with it. A leak the allocator can account
for is still a leak of the user's memory while the window is open.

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

### 7.4 What one interaction costs on a campus document

Added by the cost review, 2026-12-11, and measured by `tests/test_cost.cpp` on the project server
while other agents were building. **The document is 2000 nodes, 4000 links, 2000 statistic
selections and 500 attribute overrides** - a campus model whose scenario records something on
every node, which is how a user asks for a throughput figure per building. Both builds are given
and all four columns are real runs of this machine; `before` is this branch as it was reviewed,
`after` is the same tree with the six defects of that review fixed.

| one of these | dev before | dev after | opt before | opt after |
|---|---|---|---|---|
| a notification of one edit (`document_changed(Edited)`) — one per drag step of a node anywhere in the document | **852–876 ms** | **5.1–10.2 ms** | **772–787 ms** | **1.0–1.2 ms** |
| a notification of `Metadata` (the file moved or was saved) | 0.10 ms | 0.10–0.24 ms | 0.05 ms | 0.05 ms |
| a notification of `Reloaded` (`File > Open`) | 1627–1720 ms | 31–69 ms | 1776–1856 ms | 6.2 ms |
| one click: add a statistic, end to end — the command, the frame's validation and every rebuild | 682–756 ms | 59–69 ms | 357 ms | 18–22 ms |
| one `Edit > Undo` of that click | 403–455 ms | 22–28 ms | 195 ms | 4.1–4.8 ms |
| one scope change: selecting the document's other scenario | 582–638 ms | 12–16 ms | 343 ms | 2.8–3.5 ms |
| one pixel of a resize drag of the plot, 400 000 samples | 75 ms | 1.0–1.2 ms | 1.8 ms | 0.7 ms |
| one repaint of the plot at an unchanged size | 0.73 ms | 0.73–0.76 ms | 0.40 ms | 0.65 ms |

Where an interval is given it is the range over the runs on this machine; a single figure is one
run. Each cell is a median of five to nine timings inside one run, which is what keeps another
agent's link step out of the number - but not out of the range.

**Where the cost was**, same notification against documents that are big in one dimension at a
time (development build, before → after):

| the document | before | after |
|---|---|---|
| nothing big (4 nodes, 1 selection) | 0.7 ms | 0.3 ms |
| 2000 nodes and 4000 links, no selections | 39 ms | 2.7 ms |
| 4 nodes, 2000 statistic selections | **638 ms** | 1.5 ms |
| 500 nodes, 500 overrides | 5.6 ms | 3.7 ms |
| all of it | 740 ms | 14 ms |

The statistic table was five sixths of it: a `QComboBox` built into every one of 2000 rows, every
time any part of the document changed.

**Is anything quadratic.** Three dimensions were tried, each over an eight-fold range, and the
quantity reported is the cost PER OBJECT - flat for a linear cost, multiplied by eight for a
quadratic:

| dimension | before | after |
|---|---|---|
| the document (500 → 4000 nodes, with a selection per node), optimised | 0.128 → 0.983 ms/node, **×7.67** | 1.17 → 11.5 ms total, ×1.23 |
| the same, development build | 0.265 → 0.946 ms/node, ×3.57 | ×1.23 |
| the schema (25 → 1600 promoted attributes on a node model) | 11.0 → 20.9 ms per edit | 0.31 → 0.49 ms per edit |
| the number of series in a run directory (500 → 4000) | 0.064 → 0.048 ms/row, ×0.76 | ×0.69 |

So **yes**: the per-edit cost was essentially quadratic in the document, ×7.67 per object over an
eight-fold range in the optimised build, and a 4000-node document cost **3.9 seconds per edit**
there. It is not the kind of quadratic that comes from a nested loop in our own code - it is
`QHeaderView` in `ResizeToContents` mode re-measuring a table that is rebuilt from scratch on
every notification - which is exactly why it has to be measured rather than read for.

The schema dimension was linear before and is flat now. **The statistic list of a run directory
was never quadratic**: the per-row cost falls slightly with size and the list needs no row limit,
which answers the "a list with no row limit" question in the negative. Opening 4000 series costs
about 0.01–0.02 ms a row optimised and 0.05–0.08 ms a row in the development build, so a run with
40 000 statistics in it is about half a second optimised. The incidental change there - building
the rows into a list and adding them in one call rather than one at a time - is **within the noise
of this machine** and is kept because one model insertion is cheaper than four thousand, not
because the figure moved.

**Memory over a long session.** A hundred cycles of edit → undo → redo → open a results directory
→ `File > Open` a different document, on a 400-node document with 200 statistic selections:

| | dev before | dev after | opt before | opt after |
|---|---|---|---|---|
| resident set size | **+2.57 GB** | −33 MB | **+1.47 GB** | **+0** |
| `QComboBox` children of the dialog | 8203 → **88203** | 203 → 203 | 8203 → 88203 | 203 → 203 |

800 combo boxes a cycle, which is 200 rows times the four notifications a cycle makes.
`QTableWidget::clearContents` and `setRowCount` take the ITEMS of a row and leave its cell widget
behind; the old shape of `rebuild_statistics` set a fresh combo into every row each time. The
figure to notice is that the optimised build leaks it just as hard - this was never a sanitizer
artefact.

**Unbounded things.** The sample row limit is 2 000 000 and is said twice (2.4). Nothing in this
library recurses over the document: a subnet chain 100 000 deep - the ~4 MB valid file that
overflowed the frame's stack - leaves the dialog standing and its table correct, and there is a
test that says so. The transcript is capped by `ui::kMaxRunOutputBytes` (4 MiB) in the driver
rather than here. What is still unbounded is listed in section 9.

**Determinism.** Two fields of this dialog are not saved with the document, so they are the two
things that could make the interface change what a run produces: the thread count, and the fact
that the dialog always asks for `--progress` (it has a bar to fill), which steps the kernel and
cuts a run into more windows than a plain command-line run. Both were tried, with real
simulations of the same saved file started through the dialog:

- threads 1 against threads 4: `scalars.bin` and every file under `vectors/` **byte-identical**;
- `--progress` against no `--progress`: **byte-identical**.

The manifest is deliberately out of that comparison: `sim/modules/cli/src/run.cpp` records the
thread count in it on purpose, as a diagnostic of how the run was driven, and says so.

### 7.5 What the cost suite costs

`netlab_ui_run_tests` went from 22 cases / 985 assertions to 35 / 9323, and from 5.3 s to
**21 s** in the development build and 8.0 s optimised (Clang, development: 19 s). Most of that is
building campus-sized models - `model::ModelBuilder::build()` validates, and the suite builds
about twenty of them, the largest 4000 nodes - and three more real simulations for the
determinism and the outlived-run cases. The ctest timeout of 300 s was already far above both.

Run 8 consecutive times in the development build, plus `--order rand` and `--order decl`: no
failure. One assertion flaked before that and was changed rather than relaxed: it compared two
adjacent points of the linearity curve, which on a shared machine is a ratio of two numbers of a
few milliseconds, and it is now the cost per object across the whole eight-fold range (0.82–0.89
over eight runs, against a bound of 1.8). The schema case lost its ratio for the same reason - in
the optimised build those figures are at the clock's resolution - and keeps an absolute bound,
which is what discriminated anyway.

### 7.6 What was not run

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

## 10. The review of 2026-12-11

An adversarial review on one question: **does what the user sees match what the document holds,
and does what the editor submits mean what the user actually did?** It was not written by the
author of the code under it. Its tests are `tests/test_review_fidelity.cpp`, every one of them
driven by posting real Qt events, and **each one failed before the change beside it** — the first
run of the file failed 7 cases on 15 assertions. The two changes whose tests could still pass for
the wrong reason were checked by mutation: taking the rebuild out of `report_refusal` fails 2
assertions in 1 case, and `if (false && …)` in front of the no-op comparison fails 3.

What it found, each one written up where the decision lives rather than only here:

1. **Return in any text field activated a button** (1.1, last bullet). The seed field's Return
   saved the document to disk and started a simulation. This one is the worst of the seven: it is
   a gesture that means "I have finished typing a number" and it did a thing no undo takes back.
   It was also happening inside this directory's own tests, several of which started a simulation
   from a `type_into` without asking for one, which is why no assertion noticed.
2. **The Run button did not follow the simulator field** (section 4). With no simulator found,
   the dialog's own remedy — "type the path to the `netlab` binary" — left Run disabled for ever,
   so the dialog could not be used at all on a machine where the binary is not where it looks.
3. **A refused edit left the dialog showing the edit** (1.1). `submit()` sends no notification
   when it refuses, and the statistic table's check box and mode combo carry their own state from
   the moment they are clicked. Putting the dialog back is now `report_refusal`, and it replaces
   the mode combo *while that combo is emitting the signal that got there* — which is safe only
   because Qt defers the destruction, and that is now asserted under ASan and UBSan rather than
   assumed.
4. **A duration below one picosecond** reached `SetScenarioDuration`, was refused in the format's
   words, and left the typed text on screen over a document holding something else (1.1).
5. **An edit that changes nothing was still submitted by the statistic table** (1.1).
6. **The suggested results directory did not follow the scenario or the document** (1.4). The
   worst shape of it: `File > Open`, then Run, and the new document's results are written into
   the previous model's results tree under a scenario name that may not even exist in it.
7. **A damaged results file could make the viewer undefined** (2.3), in two int64 subtractions,
   measured with UBSan rather than argued about.

What it looked hard at and found sound, which is the half of a review that says what the coverage
was:

- **Names, not indices or pointers.** `RunDialog` holds `scenario_name_` and nothing else;
  `current_scenario()` looks it up again on every use and is willing to find nothing. The
  statistic rows carry their (scope, name) pair and the override rows their (kind, target,
  attribute) triple in item data, so a row number is never an identity — and both handlers end
  with "that selection is no longer in the scenario" rather than an assumption. The results
  list's rows carry owner and name the same way.
- **No command is submitted from `document_changed`.** The dialog's handler rebuilds and returns;
  `RunEditor::document_changed` forwards it, closes the results on `Reloaded`, and does nothing
  else. The one place that looked like a cycle — a rebuild from inside a widget's own signal —
  is the `setCellWidget` case in item 3, and it is a destruction rather than an edit.
- **Undo.** Every gesture the dialog offers is exactly one command or none: there is no drag here,
  and selecting another scenario in the combo submits nothing. The three commands added in
  section 5 each have the layer's apply → revert → whole-model-compare-equal test *and* the
  position cases that catch a revert which appends (`DeleteScenario` of the **first** of two,
  `DeleteStatSelection` of the first of three, checked entry by entry). Those were read against
  the code and found to be what they claim.
- **A hostile document.** A looping subnet parent chain cannot reach this editor: nothing here
  walks a parent chain, and the node and link lookups are flat scans over the model's own
  vectors. A statistic selection with an empty name, which makes the document invalid, is shown
  as a row, reported by the frame's status area and refused by every command — item 3 is that
  case. `nan`, `inf` and a value outside the declared range are refused by `parse_value` before
  any command exists, as 1.1 says, and the attribute kinds that have no one-line form are not
  offered at all.
- **The claims in this document that are checkable were checked on this machine**, in the
  development build (GCC 15, `-DNETLAB_BUILD_UI=ON`, ASan+UBSan, `-Werror`) unless another is
  named: `netlab_ui_core_tests` is **128 cases / 6728 assertions** exactly as section 5 says
  (27.6 s here against the 32 s in 7.2, on a shared machine); the original
  `netlab_ui_run_tests` was **22 cases / 985 assertions** exactly as section 6 said; the
  `[scale]` figures of 7.1 reproduce within a per cent (`RunReader::open` 0.4 ms, read 275 ms,
  five reductions 294 ms against 0.4, 275 and 296); `--force` is passed only with `--out` and the
  CLI does refuse to replace a directory that is not a run or sweep directory
  (`sim/modules/cli/src/run.cpp`); the duration really does travel as `<N>ps`
  (`RunRequest::command_line`); `netmodel::instantiate` really does request a vector for every
  enabled, non-`Disabled` selection (`instantiate.cpp:551`), so `--stats` really is unnecessary;
  and `kMaxRunOutputBytes` really is 4 MiB. Nothing in section 7.3's by-hand paragraph was
  re-done: it is a render, and a reviewer cannot re-read a picture.

Open, and deliberately not fixed here:

- **`validate::Window::length_s()` overflows** for a window wider than `INT64_MAX` picoseconds,
  and `reduce` computes it for every reduction including `Count`. It belongs to
  `sim/modules/validate`, not to this directory, so the viewer guards its own call (2.3) and the
  defect is left to that module's owner. Any other reader of `reduce` on a damaged series has it
  too.
- **The command line is shown with an empty model path** until the document has been saved once.
  Run saves first, so what *runs* is always a real path; what is *displayed* before the first
  save is `netlab run  --scenario base …`. It is a cosmetic lie and the fix wants a sentence
  rather than a path, which is a wording decision.
- **A statistic selection the document holds twice** (which `model::validate` refuses, so only a
  hand-made file has one) shows as two rows, and both the check box and the mode of the second
  row edit the first: `SetStatSelection` is keyed by the pair and cannot tell them apart. The
  honest fix is a command that addresses a position, which contradicts the key the rest of the
  scenario commands use, so this is recorded rather than changed.

## 11. What the cost review left open

Left open by the cost review (2026-12-11), with what is known about each:

13. **Opening a statistic blocks the GUI thread**, for about 19 ms optimised and 570 ms in the
    development build at the two-million-sample limit (7.1). That is a click the user has made,
    so it is defensible, but it is the one place in this piece where a single interaction is
    allowed to cost more than a frame and there is no progress of any kind while it does. The
    read and the five reductions are both one pass each and neither can be made incremental
    without a second thread.
14. **`suggested_out_dir` probes the filesystem for up to 999 `run-NNN` directories**, and past
    999 it always suggests `run-999`. It is now only called when the field is empty, so it is off
    the path of every edit, but a user on their thousandth run of one scenario gets a suggestion
    that is already taken - the CLI then refuses to replace it and says so, which is the right
    failure but not a helpful one.
15. **The transcript has no block limit of its own.** The driver caps the child's output at
    `ui::kMaxRunOutputBytes` (4 MiB) and drops the middle, and the dialog appends rather than
    re-setting - but every time the driver drops a middle, what is on screen stops being a prefix
    of what the run has said and the whole three megabytes is set into the `QPlainTextEdit`
    again. That is once per megabyte of child output, so a model with a print per packet arrival
    pays it repeatedly. **This was not measured**, and is listed rather than fixed for that
    reason: fixing it wants `setMaximumBlockCount` plus a decision about what the widget then
    says it is no longer showing, and guessing at the cost first would be the thing this review
    is against.
16. **The statistic list of a run has no row limit and does not need one** - it is linear, about
    0.01–0.02 ms a row optimised (7.4) - but nothing has been run against a real 40 000-series
    campus run directory. The 4000-series figures are from directories this suite writes.
