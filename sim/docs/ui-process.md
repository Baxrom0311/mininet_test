# The process editor

Status: built and tested, 2026-12-12, branch `sim/ui-process`. Directory `sim/ui/app/process`,
library `netlab_ui_process`, class `netlab::ui::proc::ProcessEditor`, tests
`netlab_ui_process_tests` (headless, `QT_QPA_PLATFORM=offscreen`, `-DNETLAB_BUILD_UI=ON`).

This is the editor the product is really about. A process model is a finite state machine with the
user's own code in its states and on its transitions, and everything a protocol in this tree does
is written as one. It is written against `sim/docs/ui-frame.md` sections 1 to 4, it uses the
commands of `sim/ui/core` and adds two to them, and it adds no model rules of its own.

The namespace is `netlab::ui::proc` and not `netlab::ui::process`, which would have been the
obvious name: inside `netlab::ui`, a namespace called `process` shadows `netlab::process`, and
every `process::FsmDef` in the directory would have stopped resolving.

## 1. What it owns, and what it does not

| the process editor owns | somebody else owns |
|---|---|
| which process model is shown, by NAME | the document, the file, the undo history: the frame |
| the diagram: the zoom, the pan, the selection, the gesture in progress | where anything is drawn: `ui::layout_fsm` |
| the panel that edits the selected state or transition | what an edit DOES: a `ui::Command` in `sim/ui/core` |
| the evaluation-order list and the two buttons that move a transition in it | the arithmetic of that move: `ui::reorder_within_state` |
| the warning list, and what each warning selects when it is clicked | what is worth warning about: `ui::fsm_warnings` |
| one status line | the property sheet, and the model's validity: the frame |

Two classes:

- **`FsmDiagram`** (`fsm_diagram.hpp`) is a `QAbstractScrollArea`. It is handed a decoded
  `process::FsmDef`, asks `sim/ui/core` where everything goes and what the engine will make of it,
  and draws that. It never sees a `model::Model`, never submits a command, and does not know which
  process model it is showing.
- **`ProcessEditor`** (`process_editor.hpp`) is the `frame::Editor`: the process-model chooser, the
  panel, the actions, the warnings, the status line, and every command.

There is no non-const `model::Model` in this directory and no second copy of anything in the
document.

## 2. The interaction model

**Choosing a machine.** A combo box of the document's process models, by name. Switching does not
carry the selection across: two machines that both have a state called `idle` do not have the same
`idle`.

**Selecting.** A click selects the state or the transition under the pointer; a click on empty
space selects nothing. A state wins over a transition that ends on it, for the reason the canvas
gives for a node winning over its links: the circle is what the user is aiming at. Escape clears
the selection. A click is never an edit (section 7, and 25 rounds of it in the gesture suite).

**Drawing a transition** is a DRAG from one state to another - press on the source, release on the
target, including the same state for a self-transition. This is the natural gesture on a diagram
and it is free here precisely because of the geometry decision in section 3: there is no position
for a drag to change, so dragging is not already taken. A gesture shorter than three pixels is a
click, so a trembling hand draws nothing; a release over empty space says "a transition has to end
on a state" and edits nothing; Escape abandons the gesture where it stands.

**Adding a state** is `Insert`, the `New state` action, or a double click on empty space. The new
state is called `st_N` for the first free N, is UNFORCED, and its name is selected in the panel
ready to be typed over. A double click on a state puts the cursor in its name field.

**Deleting** is `Delete` or `Backspace` with a state or a transition selected. `ui::DeleteState`
takes the state's transitions with it and refuses to delete the state the machine starts in while
other states remain (`EditError::InUse`); that refusal appears in the status line and never as a
dialog, and it appears **in words that say the reason and what to do about it** - `EditError`'s own
"something else still refers to it" is true of nothing here, because what stops the delete is that
the machine STARTS there (section 12, defect 3).

**Editing a state**: its name (a line edit), forced or unforced (a check box), `Start here` (the
initial state), and its enter and exit executives (monospaced plain text).

**Editing a transition**: its condition and its executive (monospaced plain text), and its position
in its source state's evaluation order.

**Zoom and pan.** Control with the wheel to zoom about the pointer, middle-button drag to pan,
scroll bars, and `Zoom in` / `Zoom out` / `1:1` / `Zoom to fit` as actions. The zoom is clamped to
1/8 .. 4.

**Nothing in this directory raises a modal dialog at all** - not one, on any path. There is no
file, no library and no long-running job here, so there is nothing to ask about.

## 3. THE GEOMETRY DECISION: the layout is computed, and nothing is dragged

The document format carries **no geometry for a state machine**. `model::ProcessModel` is a name, a
description, attributes, a `Value` state table, packet-format references and extensions;
`sim/ui/core/include/netlab/ui/fsm_codec.hpp` adds no coordinates to the encoding. So either the
layout is computed, or the format gains geometry.

**This editor computes it.** `ui::layout_fsm(def)` is a pure function of the machine: states are
laid out in the layers of a breadth-first walk from the state the machine starts in, following
transitions in declaration order, columns left to right and rows centred within a column; a cluster
the initial state cannot reach is laid out to the right of everything that can; a layer taller than
twelve spills into a second column. Transitions are quadratic curves between the rims of two
circles, bowed to a side chosen by the two state names so that `a -> b` and `b -> a` do not lie on
top of each other, and bowed further for each further transition between the same pair.

Why this and not stored coordinates:

1. **A diagram that cannot be rearranged is better than one whose arrangement is a lie.** The
   alternative that costs nothing - let the user drag, do not save it - gives an arrangement that
   is destroyed by the next `document_changed`, which arrives after every edit anywhere in the
   document. A tool that loses the user's work silently, every few seconds, is worse than one that
   never offered it.
2. **Nothing in this tree would have coordinates.** Every process model that exists today is
   authored in C++ as a `process::FsmDef` (`sim/modules/*/src/*.cpp`, and the textbook models in
   `sim/modules/process`), and none of them has an x or a y. An editor that needed geometry would
   open every one of them with all their states piled on the origin, and the first thing a user
   would have to do with a machine they did not write is lay it out by hand.
3. **A computed layout cannot hold a coordinate the view has to defend against.** The project
   canvas carries three guards for geometry read out of a document - a NaN coordinate, a finite
   coordinate out at 1e300, and a grid loop that `x += 10` cannot advance (`ui-canvas.md` 3.9). A
   layout computed from a column index has none of those shapes in it. The view still clamps
   before casting to a pixel, because a machine with a hundred thousand states is nineteen million
   units wide, but there is no undefined behaviour to reach from a document at all.
4. **It makes the diagram a function, and so testable without a widget.** `netlab_ui_core_tests`
   asks where `idle` is and whether the arrow the user can see is at a given point, with no window
   in existence, which is where the two layout defects of section 7 were caught.
5. **Determinism, the same promise the rest of the product makes.** The same machine always draws
   the same picture, in any build, on any machine, whatever order the edits were made in. Two
   people looking at one process model are looking at the same diagram, and reopening a file cannot
   rearrange it. `test_fsm_layout.cpp` asserts `layout_fsm(def) == layout_fsm(def)` and that a
   machine that has been through the codec's round trip lays out identically.

**What option (b) would have cost.** Geometry could go in `ProcessModel::extensions` (a
`NamedValue` list the format already carries and the writer already round-trips) or in a new field
of the state table at `fsm_version` 2. Either way:

- the decoder must still accept version 1 and lay those files out itself - so the computed layout
  of this section has to exist anyway, as the fallback for every file written before the change and
  every machine authored in C++;
- the encoding's own rule is that every field is written at its default, one shape, canonical
  bytes, the same machine always the same bytes. Geometry at `fsm_version` 2 would therefore be
  written for every machine whether or not anyone had ever dragged anything, which changes the
  bytes of every existing `.nlm` that holds a process model and is what `sim/docs/ui-run.md` and
  the format's own tests depend on not happening;
- a dragged position is a command, an undo entry and a modified flag, so moving a state becomes an
  edit of the document - and then two people who merely LOOK at a machine from different window
  sizes produce different files;
- and the layout of a machine nobody has arranged still has to come from somewhere, so the real
  cost of (b) is (a) plus a second source of truth, plus a migration, plus the question of what a
  stored position means when a state is renamed or deleted.

That is the trade: (b) buys a hand-arranged diagram - which for a machine of more than about twenty
states is genuinely better than any automatic layout - at the price of a format change, a
canonical-bytes change, and a layout engine that is still needed. It is listed as the first open
item in section 9, because it is the right thing to do eventually and it should be done as its own
piece of work, with the encoding's version bump and its round-trip test, rather than smuggled in
with the first editor.

## 4. Transition order is semantics, and this is how it is shown

`FsmEngine::choose` walks the transitions out of a state in **declaration order** and takes the
**first whose condition is true**. Two transitions in the wrong order are a different program. It
counts the times more than one was true (`ambiguous_transitions`) and does not complain.

### 4.1 Three roles, not two

`FsmEngine::compile` treats a condition in three ways, and the diagram shows all three because
confusing them is how a machine comes to do something its author did not intend:

| the condition | what the engine does | what the diagram shows |
|---|---|---|
| a name, e.g. `packet_ready` | evaluated in order; the first true one wins | a numbered badge: `1`, `2`, ... and the condition beside the curve |
| **empty** | compiles to no predicate, which `choose` reads as **true** - it is evaluated in order and always holds | a numbered badge and the label `(always)` |
| the word **`default`** | kept OUT of the state's evaluation list and taken only when nothing else was true, whatever its position in the table | a badge reading `D`, and `default`, and in the order list a row that says `(the fallback: no position)` |

The task this editor was built from calls the empty-condition transition "the default transition".
The engine does not: it has both, they behave differently, and `compile` is the authority. So this
editor numbers the ordered ones and marks the fallback apart from them, and the panel says in words
which of the three the selected transition is.

### 4.2 Dead code is drawn as dead code, and reported as a warning

Everything ordered after an unconditional transition out of the same state is unreachable, and so
is that state's fallback. Such a transition is drawn **dashed**, in a colour that is neither the
ink nor an error, with `[dead]` after its condition, and it appears in the warning list as
"transition 5 out of 'init' is never evaluated: an earlier transition out of that state has no
condition, so it always holds".

**It is a warning and never a refusal**, and that is a decision:

- `ui::AddTransition` **appends**, because appending is the only position that cannot change what an
  existing machine does. So the moment a user draws a second transition out of a state that already
  has an unconditional one, the new one is dead - and refusing the gesture would make it impossible
  to build the machine they are heading for, which is "this one first, that one after". They draw
  it, see it is dead, and move it earlier.
- A machine halfway through being drawn is allowed to be broken, for exactly the reason
  `ui-frame.md` section 5 gives for a model being allowed to be invalid while it is being built: a
  tool that interrupts you about a state you are three clicks away from finishing is a tool you
  stop using.
- The warning list is the same shape of read-out as the frame's validity label: words, in a corner,
  never a dialog. Clicking a row selects the thing it is about, so it is also the way to reach a
  transition that is not drawn at all (section 6).

The full list of what is reported is `ui::FsmWarningKind`: an initial state that is not a state, two
states of one name, a transition endpoint that is not a state, two `default` transitions out of one
state, an unreachable ordered transition, an unreachable fallback, a state with no transition out of
it, and **forced states that unconditionally lead round to each other** - which is the one the
engine can only discover by running into `kForcedStepLimit`, and which is certain whenever the
first transition in order out of a forced state is unconditional and leads to another forced state.
Each is something `FsmEngine` will refuse or do; none is a reason to refuse an edit.

### 4.3 Moving a transition inside one state's order

`ui::ReorderTransition` addresses the **flat** list `FsmDef::transitions`, which it must: that list
is what the engine reads and what the undo has to restore exactly. A user moves a transition within
one state's order and should not have to know what lies between them in the table, so
`ui::reorder_within_state(def, which, +-1)` computes the flat index to move to, and the editor
submits that. The function is in `sim/ui/core` with its own tests because getting the arithmetic
wrong in a widget would be an editor that silently reorders a different state's program.

The panel lists **a window of 200 rows** of that order, not all of it, and places the window so
that the selected transition is always inside it: the cap is the warning list's, for the warning
list's reason (4.2), and a state table another tool wrote can hold thousands of transitions out of
one state. Every row carries its TRUE position in the order, so the window narrows what is shown
without changing what it says; a row standing for the rest is not selectable and names no
transition. Section 12, defect 2, has the figure.

Two properties worth knowing, both pinned by tests:

- every other state's order is **untouched**, but the flat INDICES of other states' transitions do
  move, because the command erases and inserts. An editor that holds an index has to notice
  (section 5).
- `Try later` followed by `Try earlier` restores each state's order - the program - but **not the
  bytes**, when a transition of another state lay between the two being swapped: one
  erase-and-insert has to put the moved one on one side of it or the other. Two tables with the same
  per-state order are the same machine and different bytes. `Edit > Undo` is the way back to the
  bytes, and it is exact, because `FsmCommand::revert` puts the previous state table back verbatim.

## 5. The one thing in the machine that has no name

The frame's contract is to hold names, never indices or pointers (`ui-frame.md` 2.1). A state has a
name. **A transition does not**: `TransitionDef::name` is optional, the format does not require it
to be unique, and every command in the FSM set addresses a transition by its position - which it has
to, or it could not delete the second of two unnamed transitions.

So the selected transition is held as an index, and the editor carries a **fingerprint** of it - all
five fields, length-prefixed - taken when the panel was loaded. After every change:

1. if the transition at that index still matches the fingerprint, nothing happens;
2. otherwise, if exactly one transition in the machine matches it, the selection follows it there;
3. otherwise the selection is dropped and the panel closes.

An undo of a reorder is the ordinary way (2) and (3) happen. The outcome worth going to this trouble
to avoid is case (3) silently becoming case (1): editing the condition of a program the user is not
looking at. The code fields commit to the state name or the transition index the field was LOADED
for, not to whatever is selected when the focus leaves, for the same reason.

**An edit to the transition's own fields moves the fingerprint with it**, and it has to be moved
BEFORE the command is submitted, because `submit` announces the edit synchronously and the rule
above then runs against the fingerprint it finds. Leaving the pre-edit one there made every
condition and executive edit look like case (3) or - when some other transition happened to hold
exactly the pre-edit contents - case (2) onto an arrow the user had never touched. That was defect
1 of section 12, and it was the first thing this editor did wrong.

What this mechanism still cannot do: an UNDO of a condition or executive edit is case (3), because
`document_changed(Edited)` does not say what changed, so the editor cannot tell "the transition I
am showing has been put back" from "a different transition now holds what I was showing". The
selection is dropped and the panel closes, which is the safe answer rather than the right one.
Telling them apart needs `ui::Command` to be able to say what it touched - the same change
`ui-frame.md` 3.1 names for carrying a selection across a rename - and it is open item 11 below.

## 6. The user's code, and a state table this build cannot read

**The code is text.** A state's enter and exit executives and a transition's condition and
executive are `String` in the encoding, nothing in this product parses them, and the specification
warns the first wave not to assume an executive name is a C++ identifier chosen by a programmer -
once a user types them, they will not be. `CodeEdit` is a `QPlainTextEdit` in the system's fixed
font, with no completion and no syntax check. It commits when the focus leaves it or on
`Ctrl+Return`; `QPlainTextEdit` has no `editingFinished`, which is why there is a subclass at all.

The same rule as every other field in this interface, and it is the frame's: **a value the document
will not hold is not an edit, and the widget always shows what the document holds.** Text equal to
what is stored submits nothing (the commands answer `NothingToDo`, and the editor does not even
ask); a refused edit - a name that is taken, a name longer than the format carries, a second
`default` out of one state - puts the widget back to the document's value and says so in the status
line. The consequence to know: if the document changes under a field the user is typing in, the
field is reset to what the document holds, and the uncommitted text is lost. That is the rule
working, not failing, and the only route to it is an undo or another view editing the same machine.

**`FsmCodecError` is shown, with its path.** The decoder never throws and never partially fills; on
a problem it returns the dotted path of the field it refused. That path is what the user sees:

> This process model's state table cannot be read: `states[1].forced`: expected a bool field here

The diagram is then blank, every editing action is disabled, and the other process models in the
document are still reachable through the chooser. A `fsm_version` this build does not read is
refused by name - "this build reads state-table version 1, the document says 2" - which is what the
codec promises. **An empty compound is not an error**: it is exactly what a freshly created
`ProcessModel` holds, and it opens as a blank sheet with `New state` enabled.

**A state whose name is the empty string** is a state like any other here. `ui::check_name` will
not make one, so it can only come from another tool, but `FsmDef` carries it, `layout_fsm` draws it
and a click selects it - so the panel edits it: its name, its forced flag and both executives. The
editor keeps "which state the panel is loaded for" and "whether it is loaded for one" as two
separate things for exactly this reason; reading the second off the emptiness of the first made
that state's fields commit nothing at all, silently, and the panel went on showing text the
document did not hold (section 12, defect 4).

A transition whose `from` or `to` is not a state of the machine is **not drawn** - a curve to
nowhere would be a curve to the origin, which is a lie about where it goes - and no part of the
sheet answers for it. It is still reachable: its warning row selects it, and `Delete` then removes
it. That is the way out of a table another tool wrote badly.

## 7. The frame's contract, kept

- **Names, never indices or pointers**, with the one exception of section 5, which is argued rather
  than assumed. The process model, the selected state and the state a connect gesture started on
  are names, looked up again after every change, and each is willing to find nothing: the chooser
  falls back to the first process model and then to none, the selection is dropped, and a drag whose
  source state was deleted from another view is abandoned and says so.
- **No command is submitted from `document_changed`,** in any branch. Every commit path checks a
  `loading_` flag, which is set for the whole of a rebuild - because a widget that loses the focus
  BECAUSE the panel is being refilled would otherwise submit a command from inside a notification.
  A counting editor in the test suite asserts that one edit produces exactly one notification.
- **One gesture is one undo entry.** This editor needs no coalescing at all:
  `DocumentHost::submit_coalescing` exists for a drag that emits a command per mouse event, and the
  only drag here submits nothing until the button is released, so it is one command by construction.
  A gesture that changes nothing - a click, a drag that ends on empty space, a trembling hand,
  typing a value back - submits no command and makes no undo entry.
- **The editor never touches the history.** Undo and redo are the frame's `Edit` menu.
- **The shared attribute inspector** is driven by `report_selection`. A state is reported as
  `Selection::Kind::State` with the process model as its container. A transition is reported as
  NOTHING, because the frame's selection has no kind for one, and reporting it as a state of the
  same name would be worse than reporting nothing.
- **`sim/ui/app/CMakeLists.txt` was not edited**: it globs this directory. `sim/ui/app/frame/
  CMakeLists.txt` and `main.cpp` each gained one line, which is how the frame says which editors the
  application contains.

## 8. What was measured, and on which build

Two builds of the same tests, on the project server (32 cores, shared with other agents building at
the time), both GCC 15.2.0:

- **development** - unoptimised with ASan and UBSan, `-DNETLAB_BUILD_UI=ON`, which is what `ctest`
  runs;
- **optimised** - `-DNETLAB_SANITIZE=OFF -DCMAKE_BUILD_TYPE=Release`, which is what an interface
  ships as.

The test prints which build it is in, from `__SANITIZE_ADDRESS__`, so a figure cannot be quoted
without it.

### 8.1 One interaction with a 500-state machine

500 states and 2000 transitions - far larger than any process model in the reference's standard
library, and about twenty times the largest in this tree. Viewport 859x500. Each figure is the
median of five to nine timings inside one run.

| one of these | development | optimised |
|---|---|---|
| `document_changed(Edited)`: decode, layout, warnings, panels, warning list | **66.8 ms** | **2.0 ms** |
| `document_changed(Metadata)` (the file moved) | 0.00 ms | 0.00 ms |
| `document_changed(Reloaded)` | 66.9 ms | 2.0 ms |
| one repaint, 1:1 | 7.7 ms | 4.0 ms |
| one repaint, zoomed to fit (every state on screen) | 14.4 ms | 6.9 ms |
| one click on a state | 0.03 ms | 0.00 ms |
| one click on empty space (every curve sampled) | 3.3 ms | 0.25 ms |
| `Zoom to fit` | 0.00 ms | 0.00 ms |
| one edit, end to end (the command, the revalidation, every editor's rebuild) | 127 ms | 4.0 ms |
| one `Edit > Undo` of it | 85.7 ms | 2.5 ms |

A click on a STATE is answered without looking at a single curve, because `hit_test_fsm` takes the
states first and returns; the honest worst case is the click on empty space, which samples all two
thousand curves before answering that there is nothing there.

The same split inside `sim/ui/core`, from `netlab_ui_core_tests` on the same machine:

| | development | optimised |
|---|---|---|
| `layout_fsm`, 500 states / 2000 transitions | 41.8 ms | 2.0 ms |
| 500 hit tests, each on a state | 9.3 ms (0.019 ms each) | 0.72 ms (0.001 ms each) |
| `fsm_warnings` on the same machine | 53.0 ms | 2.4 ms |

`fsm_warnings` was 98 ms before it stopped laying the machine out a second time and stopped being
states-times-transitions in two places; that is why it takes a layout as a second argument, and why
the editor computes the layout once and passes it.

### 8.2 Is anything quadratic

The cost per state of one notification, over an eight-fold range: flat for a linear cost, multiplied
by eight for a quadratic one.

| the machine | development | optimised |
|---|---|---|
| 125 states, 500 transitions | 14.3 ms (0.114 ms/state) | 0.46 ms (0.0036 ms/state) |
| 250 states, 1000 transitions | 31.0 ms (0.124 ms/state) | 0.97 ms (0.0039 ms/state) |
| 500 states, 2000 transitions | 65.7 ms (0.132 ms/state) | 1.94 ms (0.0039 ms/state) |
| 1000 states, 4000 transitions | 139.7 ms (0.140 ms/state) | 5.81 ms (0.0058 ms/state) |
| **cost per state over the range** | **x1.22** | **x1.59** |

So **no**. The test asserts the ratio stays under 3, which is a shape and not a few milliseconds,
and a quadratic cost would be 8.

### 8.3 Hostile sizes, and memory over a long session

- A machine of **2000 states and 8000 transitions**, which is what a table written by another tool
  could hold: it **opens in 773 ms** in the development build and **29 ms** optimised, and one click
  on a state costs 1 ms and 0 ms. Printed by the robustness suite, with bounds of 60 s and 20 s so
  that a hang fails rather than runs for ever.
- **A thousand dead transitions out of one state** - every one after the first unconditional one -
  open with the warning list showing 200 rows and a 201st saying how many more. Without that cap the
  list would build a widget per warning, and a machine can be wrong in thousands of places at once.
- **100 rounds of two edits, an undo, a redo and a repaint on a 200-state machine**: resident set
  size **+235 MB** in the development build and **+142 MB** optimised, with the undo history at
  **268 MB and 28 entries forgotten**. That is not a leak and it is not this editor's doing: every
  FSM command keeps the process model's whole previous state table so that it can put it back
  verbatim, so the history grows with the SIZE OF THE MACHINE per edit. `ui::Document` has a
  256 MB budget and starts forgetting its oldest entries, which is what the figure shows happening;
  `document.hpp` recorded the same number from the other side before this editor existed. The test
  asserts the history stays inside the budget.

### 8.4 What was run

- **GCC 15.2 + ASan/UBSan**, `-DNETLAB_BUILD_UI=ON`: all five interface suites pass through `ctest`
  (`netlab_ui_core_tests` 38 s, `netlab_ui_process_tests` 39 s, `netlab_ui_canvas_tests` 47 s,
  `netlab_ui_frame_tests` 54 s, `netlab_ui_run_tests` 21 s).
- **Clang 21.1.8 + ASan/UBSan**, separate build directory: the same five suites pass (process 19 s).
- **GCC optimised, no sanitizers**: `netlab_ui_process_tests` and `netlab_ui_core_tests` pass, and
  are where the right-hand column of 8.1 comes from.
- **TSAN** is not applicable: nothing in this library starts a thread.
- The whole tree in the development build: **35 of 35 `ctest` suites pass**, which is everything
  but the two gates below.
- The two long validation gates (`netlab_validate_suite`,
  `netlab_validate_case_eth_coax_collisions`, about 40 minutes between them) were not re-run:
  nothing here touches a module they cover.

### 8.5 The application really contains it

`netlab_ui_process` is registered in `sim/ui/app/frame/CMakeLists.txt` and `main.cpp`, so
`netlab-studio` links it: `nm -C netlab-studio` shows 198 symbols of `netlab::ui::proc`, among them
`ProcessEditor::ProcessEditor(DocumentHost&, QWidget*)` and
`FsmDiagram::set_machine(process::FsmDef)`.

Opened against a real packed `.nlm` - a model built as JSON with a `fsm_version` 1 state table and
packed with `netlab pack`, which validates it - with `QT_QPA_PLATFORM=offscreen`, the optimised
`netlab-studio` **stays up with nothing on stdout and nothing on stderr** but the offscreen Qt
plugin's own `propagateSizeHints` note.

A silence with no control proves nothing, so the negative control: the same binary, given a text
file, **refuses it by name and exits 2** -

```
netlab-studio: /.../notes.txt could not be opened: not an .nlm file (missing identifier)
```

And because a manual run only shows that nothing complained, the same path is driven inside the
suite: `test_process_robustness.cpp` saves a document to a real `.nlm`, opens it with
`ui::Document::open`, builds a `ProcessEditor` on it and asserts the machine that is drawn - three
states, four transitions, `init` forced and initial, transition 0 unconditional, transition 1 first
in its order, transition 2 the fallback, no warnings - and then makes an edit through it and reads
the result back out of the reopened document.

## 9. The tests

`netlab_ui_process_tests`, Catch2 with its own `main()` (a `QApplication` has to exist before the
first widget), `QT_QPA_PLATFORM=offscreen`. **50 test cases, 1112 assertions** (45 and 982 before
the review of section 12; measured by running the binary, GCC 15.2 development build). Plus 13 cases in
`netlab_ui_core_tests` for the layout, the order arithmetic, the warnings and the two new commands,
which took that suite from 134 cases and 6892 assertions to 147 and 7119 (measured by
building it without the new file and with it).

Gestures are **real Qt events** - `QMouseEvent`, `QWheelEvent`, `QKeyEvent` sent through
`QApplication::sendEvent` to the widget that would receive them, which for the pointer is the
diagram's viewport. Calling the editor's slots directly would test the slots and skip the thing most
likely to be wrong: which pixel the event carries, whether the widget was enabled, and whether the
connection was ever made.

- `test_process.cpp` - what is drawn, and what each edit does to the DOCUMENT, decoded afresh out of
  the state table rather than read back off the view: adding, renaming, forcing and deleting a
  state, each as one undo entry and all of it undoing to a model that compares equal; the initial
  state, including a button that says which state the machine starts in; the enter and exit
  executives, with two lines and characters that are not an identifier; drawing a transition by
  dragging; a self-transition; a condition and an executive; the order list's numbering with the
  fallback apart from it, and moving a transition both ways; the selection reaching the frame, and a
  transition reporting nothing; and four shapes of unreadable state table, each asserted on the PATH
  the codec refused.
- `test_process_gestures.cpp` - a click selects and is not an edit, 25 rounds of it; a state winning
  over the transition that ends on it; a trembling hand; a drag onto nothing; Escape; a source state
  deleted mid-gesture; the hit target being the shape that is drawn, at 1:1 and at 2x; a
  control-wheel zoom keeping the point under the pointer, and the zoom bounds; a middle-button pan;
  the actions being built once and owned by the editor; and one edit being exactly one notification,
  through a counting editor.
- `test_process_robustness.cpp` - a 2000-state machine; a state table that is not a compound; one
  nested 200 deep; two states of one name; a transition to a state that is not there, and deleting
  it from the warning list; a thousand warnings; a forced loop and the edit that fixes it;
  `File > New`; a document replaced by a different one **that uses the same names**; the process
  model vanishing under the editor, through a `DocumentHost` of the test's own; a name longer than
  the format carries; the selected transition's index being checked against what it pointed at; the
  real `.nlm` round trip of 8.5; and fifty edits with fifty undos.
- `test_process_cost.cpp` - section 8's figures, plus two cases that assert a shape: the cost per
  state over an eight-fold range, and one edit being one rebuild.
- `test_process_fidelity.cpp` - the four cases of section 12, written by a reviewer who did not
  write the editor: the selected transition surviving an edit to its own fields and an undo of one;
  two transitions identical in every field, edited twice; a state whose name is empty; the order
  list of a state with eight thousand transitions out of it; and the refusal that explains itself.

**Five defects, each found by a test that fails without the fix:**

| what was wrong | what found it |
|---|---|
| `a -> b` and `b -> a` got the **same control point** - the perpendicular flips with the direction and the side was flipped again by the name order, so the two arrows lay exactly on top of each other and the hit test returned whichever came last in the table | `test_fsm_layout.cpp`, "a click lands on what the diagram draws" / "the two directions between one pair of states bow to opposite sides" |
| a click exactly where an arrow meets a state selected the **arrow**: the rim is part of the circle and the comparison was strict, with about 1e-13 of arithmetic error in the point | `test_fsm_layout.cpp`, "a click lands on what the diagram draws" / "a state wins over a transition that ends on it" |
| the hit radius was divided by the zoom, copied from the canvas - but a state here is drawn in MODEL units and grows with the zoom, so the target was a quarter of the circle at 2x | `test_process_gestures.cpp`, "the hit target is the same number of pixels at every zoom" |
| a new document that happens to use the same state names opened with its own state **selected and its code in the panel**, because `set_machine` keeps a selection whose name still resolves; the frame drops the EDITOR's selection on a reload, and the diagram's has to go too | `test_process_robustness.cpp`, "a document replaced by a different one that uses the same names" |
| a drag whose source state was deleted from another view was abandoned **silently** | `test_process_gestures.cpp`, "a transition whose source state is deleted mid-gesture is abandoned" |

And one in the test harness itself, which is worth recording because it is the kind that makes a
suite worthless: `click_button` sent a press at the centre of a button that had just been shown and
**never laid out**, so its rectangle was zero pixels wide, the press was outside it, and
`QAbstractButton` ignored it. Every assertion about the widget passed and none about the document.
The helper now settles the layout first and refuses a widget of zero size.

## 10. What was added to `sim/ui/core`

All of it Qt-free, with tests in the same commit.

| addition | why it is there and not in the widget |
|---|---|
| `SetStateEnterExec`, `SetStateExitExec` | **the two new commands.** A state's enter and exit executives were the one thing in a machine that no command could change, so there was no way to edit them without a back door in the app layer. Two commands and not one, because they are two undo entries. Each returns `NothingToDo` when set to the text it already holds |
| `netlab/ui/fsm_layout.hpp`: `layout_fsm`, `FsmLayoutParams`, `FsmStateItem`, `FsmTransitionItem`, `fsm_curve_point` | section 3. The diagram's geometry is a pure function of the machine, and a function belongs where it can be tested without a window |
| `hit_test_fsm`, `FsmHitParams` | the hit test measures the shape that is DRAWN, and a view may not carry a second one. The two numbers are drawn differently and only one of them scales with the zoom, which is said in the source where someone copying the canvas would otherwise get it wrong |
| `FsmRole`, `transitions_in_order` | the engine's three roles for a condition, and one state's evaluation order, in one place, so the diagram, the panel and the warnings cannot disagree about them |
| `reorder_within_state` | section 4.3 |
| `fsm_warnings`, `FsmWarningKind`, and its overload taking a layout | section 4.2, and section 8.1 for why the overload exists |

`SetTransitionCondition`, `SetTransitionExecutive` and `ReorderTransition` were NOT changed to
return `NothingToDo` for a no-op, although `ui-canvas.md` 3.4 left that open for whoever first
needed them. The editor does not submit those no-ops at all - a field holding the document's own
value is not an edit - and changing the existing commands' answers would change what a suite
written against them asserts, for a path this editor cannot reach. It is item 7 in section 11.

## 11. What is NOT done

1. **No stored geometry, so no hand-arranged diagram.** Section 3 is the decision and what the
   alternative costs. For a machine of more than about twenty states a human arrangement is better
   than any automatic one, and the way to get there is `fsm_version` 2 (or `ProcessModel::
   extensions`) as its own piece of work, with the version bump, the fallback layout for version 1,
   and the canonical-bytes question answered deliberately.
2. **The automatic layout is a breadth-first ranking and nothing cleverer.** It never overlaps two
   states and it never puts a transition under a state it does not touch, but it does not minimise
   crossings, and a machine whose transitions mostly go backwards reads as a lot of long curves. A
   layered layout with crossing reduction would be a strict improvement and is a day's work on top
   of `layout_fsm` with no change outside it.
3. **A process model cannot be created, renamed or deleted here.** There is no `AddProcessModel` in
   `sim/ui/core` at all; a process model arrives in a document with a node model placed from a
   library (`ui::ImportNodeModel`). The editor says so when the document has none. Adding the
   command is small; deciding what happens to the modules that refer to one when it is deleted is
   the part that needs a decision.
4. **Five fields of `FsmDef` are carried but not edited**: `attributes` (the model's own attribute
   interface), `state_vars`, `temp_vars`, `intrpts` (the module-level interrupt settings) and
   `subqueue_count`, plus `FsmDef::doc` and the per-state and per-transition `doc` and `name`. The
   codec round-trips all of them and no edit here loses one; they are the next panel.
5. **A duplicate state name cannot be resolved from here.** Both states are drawn and the warning
   says there are two, but every command addresses a state by name and finds the first, so the
   second cannot be renamed or deleted. A table like that can only come from another tool, and the
   way out would be a command that addresses a state by index.
6. **The transition order is moved one place at a time**, by two buttons. Dragging a row of the
   order list would be the natural gesture and `ReorderTransition` already supports an arbitrary
   move; what is missing is the drag-and-drop model in the list widget and the test for it.
7. `SetTransitionCondition`, `SetTransitionExecutive` and `ReorderTransition` still answer `Ok` to a
   no-op (section 10).
8. **The warning list is capped at 200 rows**, and so is the evaluation-order list (4.3). A machine
   with more problems than that says how many more and no longer lets the user click each one; a
   state with more transitions out of it than that shows a window of the order around the selected
   one and says how many are not shown, and the two ends of the order are then reachable only by
   moving the selected transition towards them.
9. **No level of detail below 0.45 zoom** beyond dropping the labels: the circles stay the same size
   in model units, so a 2000-state machine zoomed out is a field of circles. The canvas has the same
   gap from the other end (its icons never shrink).
10. **The states' positions are not searchable**: there is no "find the state called ..." for a
    machine too large to look at, and on a 2000-state machine that is the first thing a user would
    ask for.
11. **An undo of a condition or executive edit drops the selection**, because `document_changed`
    does not say what changed. Section 12.3.

## 12. What a fidelity review found

Reviewed on branch `sim/ui-process-review-fidelity` by someone who did not write the editor, on one
question: **does what the user sees match what the document holds, and does what the editor submits
mean what the user actually did?** Four defects, each with a test in `test_process_fidelity.cpp`
that fails without the fix, and the fixes are all in `sim/ui/app/process` - nothing in
`sim/ui/core` needed changing, and no command was added.

### 12.1 The four defects

**1. Editing a transition's condition or executive let go of it - or moved the panel onto a
different transition.** `follow_transition` compares the fingerprint the panel was loaded with
against the transition at the panel's index after every change (section 5). An edit to the
transition's own fields changes those fields, so after the editor's OWN edit the pre-edit
fingerprint matched nothing and the selection was dropped: typing a condition and committing it
closed the panel, deselected the arrow and emptied the order list. Worse, when another transition
in the machine happened to hold exactly the pre-edit contents - two transitions identical in every
field, which `FsmDef` permits and two drags of the same arrow produce - the rule found that one and
followed it, so the panel silently moved to an arrow the user had never touched, and the NEXT edit
landed there. Editing one arrow twice left `{"first", "second", "done"}` in the table where
`{"second", "ready", "done"}` was what the user did. Fixed by moving the fingerprint to the
transition's post-edit contents before submitting, and putting it back if the edit is refused
(`ProcessEditor::send_transition_edit`). Two existing cases in `test_process.cpp` had been written
around the symptom, re-selecting the transition by hand after editing it.

**2. The evaluation-order list was unbounded.** The warning list is capped at 200 rows with the
argument that a machine written by another tool can be wrong in thousands of places at once (4.2);
the order list, which builds one `QListWidgetItem` per transition out of the selected transition's
source state, had no cap at all. On a state with 8000 transitions out of it - a third of the size
the robustness suite already opens, and a thousand of them out of one state is already a case there
- selecting one arrow cost **1601 ms of layout in the development build** (GCC 15.2, unoptimised,
ASan+UBSan) and 8000 rows. It is now a window of 200 placed around the selected transition:
**0 ms**, 202 rows at most, each still numbered with its true position in the order. The per-edit
cost was not the problem and did not change (406 ms with the panel open against 508 ms with it
closed, on that machine, which is the decode and the layout, not the list).

**3. "Something else still refers to it" was not the reason.** `ui::DeleteState` refuses to delete
the state the machine starts in with `EditError::InUse`, and the status line printed that error's
generic words. Nothing else refers to it; what stops the delete is that the machine starts there,
and what the user has to do is name another initial state first. The status line now says that,
keeping the "not done: " prefix every refusal in this editor carries. The rule stays in the
command, where it is tested; only the wording of the one refusal a view can explain better moved.

**4. A state whose name is empty could not be edited, and the panel said nothing.** `panel_state_`
doubled as "which state the panel is loaded for" and "whether it is loaded for one", so every
commit path read an empty name as "no state" and returned. A state named "" cannot be created here
(`ui::check_name` refuses it) but `FsmDef` carries one, the codec reads one, and the diagram draws
and selects one - so a table another tool wrote put the user in front of a panel whose name field
and both code boxes accepted typing, submitted nothing, said nothing, and went on showing text the
document did not hold. That is the one rule section 6 states, broken. The two are now separate
(`panel_has_state_`), and such a state can be renamed - which is the way out of such a table.

### 12.2 What was looked at hard and found sound

- **Every other name the editor holds.** The process model, the selected state and the drag's
  source state are re-looked-up after every change and each is willing to find nothing; the paths
  that drop them are exercised by the robustness suite and were re-read against the commands they
  submit. A `RenameState` that MOVES the selected state's name re-selects the new name after the
  edit and leaves the panel loaded for the state the user is looking at.
- **No command from inside `document_changed`.** Every commit path checks `loading_`, which is set
  for the whole of `rebuild` and of `refresh_panels`, and the fixes above did not add a path that
  escapes it: the one `refresh_panels` added (a refused transition edit) runs after `submit` has
  returned, not inside a notification. The counting editor in the gesture suite still sees exactly
  one notification per edit.
- **Refused edits.** A refused rename, a refused `default`, a name too long for the format and a
  refused forced-flag change all put the widget back to the document's value and say so; the check
  box, which carries its own state the moment it is clicked, is reset from the document rather than
  from what was wanted. The combo box is not an edit at all - it chooses which machine is shown.
- **Undo.** Fourteen gestures in one session - add, rename, force, two executives, two drags, a
  condition, an executive, both reorder buttons, `Start here` and two deletes - undo to a model
  that compares EQUAL to the one before them, lists in their original order included, because
  `FsmCommand::revert` puts the previous state table back verbatim. A click, a trembling drag and
  typing a value back make no entry.
- **Hostile tables.** A state table that is not a compound, one nested 200 deep, a `fsm_version`
  this build does not read, two states of one name, an endpoint that is not a state, a machine with
  no states at all and 8000 transitions out of one state: each is shown rather than refused, none
  hangs, and none is made unsaveable by an edit. The layout cannot produce a NaN coordinate because
  it is computed from column indices (section 3, reason 3), and the view clamps before every cast
  to a pixel.
- **The geometry decision.** Nothing was added to the on-disk encoding: `fsm_codec.hpp` and
  `fsm_codec.cpp` are untouched by this editor's commits, so no file written before it reads
  differently and the bytes of every existing `.nlm` are what they were. That is section 3 kept,
  not merely argued.
- **Section 8.5.** The two named symbols are in `netlab-studio`, and the negative control
  reproduces exactly: a text file is refused by name with exit 2. The symbol COUNT in 8.5 is of the
  optimised binary; the development build has 359, so that figure is a property of the build and
  not of the editor.

### 12.3 Known, and not fixed here

- An undo of a condition or executive edit drops the selection (section 5). Telling "put back"
  from "a different transition now holds this" apart needs `ui::Command` to say what it touched.
- Clicking the second of two states of one name shows the FIRST one's properties in the panel,
  including its forced flag, while the diagram draws both as selected. Section 11.5 records that
  the second cannot be renamed or deleted; it is the same cause - every command addresses a state
  by name - and the panel is the part of it that is visible.
