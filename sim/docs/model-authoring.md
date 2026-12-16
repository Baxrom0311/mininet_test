# Authoring a model: how a user's own code becomes simulation behaviour

Status: **design, nothing implemented.** This document settles the shape of the work and names what
is still unmeasured. It is written before the code so that the decision can be argued with rather
than discovered afterwards.

## 1. The gap this closes

A user of this product can today build the inside of a node and the shape of its state machine, and
cannot give either of them any behaviour of its own.

What already works, verified by reading the code rather than by recollection:

| | where |
|---|---|
| add, delete, rename a module; change its kind; wire streams and statistic wires between modules; bind a process model to a module; set and clear its attributes | `sim/ui/core/include/netlab/ui/node_model_commands.hpp`, exposed in the node editor as the `Connect` / `Disconnect` actions and the `Connections` table (`sim/ui/app/node/src/node_editor.cpp`) |
| add, delete, rename a state; set the initial state; mark a state forced; add, delete and reorder transitions; set a transition's condition | `sim/ui/core/include/netlab/ui/fsm_commands.hpp` |
| type text into a state's enter and exit executive and a transition's executive | `CodeEdit` in the process editor |
| add, delete, retype, resize and reorder the fields of a packet format | `sim/ui/core/include/netlab/ui/packet_commands.hpp` |

What does not work, and why:

**1. The text a user types is not code — it is a lookup key.** `StateDef::enter_exec` is documented
in `sim/modules/process/include/netlab/process/fsm.hpp:33` as a "bound executive name". At
instantiation `sim/modules/process/src/fsm.cpp:51` resolves it with `Bindings::find_exec`, and a
name that is not in the registry fails the model with `FsmErrc::UnboundExecutive`. The registry is
filled from C++ only, by `Bindings::exec("name", &Derived::method)` (`fsm.hpp:101`). So a state can
point at behaviour a C++ programmer compiled in, and a user cannot write behaviour at all. The
process editor's own specification already saw this coming and told the first wave not to assume an
executive name is an identifier chosen by a programmer — "once a user types them, they will not be"
(`ui-process.md` section 6).

**2. No model can be created from nothing.** `sim/ui/core` has `AddModule`, `AddState`,
`AddTransition`, `AddField`, `AddNode`, `AddLink`, `AddSubnet`, `AddScenario` — and no
`AddProcessModel`, `AddNodeModel` or `AddPacketFormat`. A model enters a document only by being
placed from a library. The model layer is ready for one (`ui-process.md` section 6 records that an
empty state table "is exactly what a freshly created `ProcessModel` holds"); the command to make it
is missing.

Together these are the difference between an editor of models and a tool for authoring them, and
the second is the point of the product.

## 2. What the reference does, observed

From the study notes outside this repository (`~/netlab-oracles/opnet-study/`), all of it observed
on the installation rather than taken from documentation:

- A process model file holds **declaration blocks**, the FSM's states and transitions with their
  canvas coordinates, **and the user's C code, stored inside the model file, one source line at a
  time**. The model file is the source of truth.
- **There are six code blocks, not the three the file-format note had named.** The process editor's
  toolbar carries one button each, and they are, by their captions: state variables, temporary
  variables, header block, function block, diagnostic block, termination block. The first opens the
  members that persist for the life of one process, the second the ones that do not, the third the
  declarations the unit begins with, the fourth the helpers the states call, and the last two are
  entry points the kernel calls rather than the state machine — one for a debugging hook, one for
  the end of the run. This settles open item 1 below, and it settles it **larger** than the design
  guessed.
- **Compiling is a first-class action in the editor, not a side effect of running.** The process
  editor has its own `Compile` menu beside `FSM` and `Code Blocks`. So the author's loop is edit,
  compile, read diagnostics — which is why section 3.4 is a phase of its own here.
- **The editor shows how much code each state holds.** Under every state in the diagram is a pair
  of numbers, the line counts of its entry and exit blocks (`47 / 16` on one state of the Ethernet
  MAC model, `224 / 270` on another). A state's weight is visible without opening it.
- A separate tool **generates a C translation unit** from that model file. In the shipped library
  there are 353 model files and only 172 generated units, so the generated file is a build artefact
  and not part of the model.
- The generated C is compiled by an **external, ordinary C compiler** — the installation's `PATH`
  carries Visual C++ 8 and `VCINSTALLDIR` beside the product's own `bin`.
- A further tool binds compiled process objects together with the simulation kernel into a
  standalone executable.

So the reference's answer to "how does a user change a protocol" is: **the user writes real code in
the model, a generator turns the model into a compilation unit, and a real compiler builds it.**
Three alternatives were considered and this is the one adopted, for the reason that it is the only
one that makes the 1:1 claim honest.

## 3. The design

The decisive and fortunate fact: **the simulation engine needs no change.** `Bindings` is already a
map from a name to a callable, and `FsmEngine` already resolves state and transition executives
through it. A generated C++ class that registers its own methods under exactly the names the FSM
already carries plugs into the existing interface without the engine knowing where the callable
came from. Everything below is additive.

### 3.1 The model carries code

`StateDef` and `TransitionDef` keep their executive **names** — they are the FSM's own wiring and
the diagram's labels — and gain the **bodies**:

- `StateDef`: `enter_code`, `exit_code`
- `TransitionDef`: `condition_code`, `executive_code`
- `ProcessModel`: **all six blocks, and all six are needed.** A header block (what the unit begins
  with: includes and file-scope declarations), state variables (the members that persist for the
  life of one process), temporary variables (the ones that do not), a function block (the helpers
  the states call), a diagnostic block and a termination block.

  The last two are the ones the first draft of this design left out, and they are in deliberately.
  They are entry points the **kernel** calls rather than the state machine, and that is exactly why
  no state is a natural home for them: a protocol a user writes has an end-of-run obligation — a
  counter to flush, a queue to account for, a statistic to close — that does not belong to any one
  state, and a model that cannot be asked to describe its own state is a model whose author debugs
  it by rebuilding it. Decided 2026-12-14. This closes open item 1 below.

Serialisation is additive by luck of an earlier decision: `model::ProcessModel::state_table` is an
opaque `Value` compound (`sim/modules/model/include/netlab/model/model.hpp:118`) with a
`fsm_version` the codec checks by name, and there is an `extensions` list beside it. A document
written by this build stays readable by an older one until `fsm_version` is raised, and the codec
already refuses a version it does not know **by name** rather than by crashing.

### 3.2 The generator — BUILT

`netlab::process::generate(const FsmDef&, const GenOptions&)` in
`sim/modules/process/{include/netlab/process/generate.hpp, src/generate.cpp}`.

From (FSM + blocks) it emits one C++ translation unit: the header block at file scope, a class
deriving from `process::Process`, the state and temporary variables as members, the function block
as member functions, one method per state entry and exit that has a body, one `bool` method per
transition condition and one `void` per transition executive, `diagnostic()` and `terminate()`, a
`table()` that rebuilds the `FsmDef`, a `bind(Binder&)` registering each method under the name the
table carries, and an `extern "C"` entry point that registers the model under the author's own name.

Four things it does on purpose:

- **A method is emitted only where there is a body.** An empty one would be dead code in the
  artefact, bound to nothing and called by nothing.
- **The table names the generated method where the author wrote code, and keeps the model's own
  name where they did not.** A model that binds its own hand-written C++ still works; the generator
  does not invent a name that no method answers to.
- **`#line` around every author block, both ways, and named per BLOCK.** Opening it points the
  compiler at the author's own line; closing it hands our own file back, without which every
  diagnostic *after* a block would be reported against the author's file at a line it does not
  have. The file name it gives is `<origin>/<owner>.<kind>` — `my_mac.nlm/idle.enter`,
  `my_mac.nlm/tr_again.cond`, `my_mac.nlm/function` — and **not** the model's name, because every
  block opens at line 1: with one shared name, a diagnostic reported at line 1 could not be
  attributed to any of them. `LineMap` cannot settle it either, since it is keyed on the
  *generated* line number and the directive is exactly what stops the compiler reporting those.
  So the two lookups are for the two cases, and both exist: `by_tag` when the directives are on,
  `at` / `author_line` when they are off.
- **It is a pure function.** Nothing in it opens a file, runs a compiler or reads a clock. That is
  what lets the tests assert the emitted text on a machine with no toolchain, and
  `test_generate.cpp` asserts the purity itself: the same model twice gives the same bytes.

It refuses these structural things and nothing else: a model with no name, a name with no character
that can appear in an identifier, two names that generate one method (**both** are named in the
message), a state with no name, a transition that carries code but has no name to call its method
after, and two names that are simply the same. The identifier a name becomes also avoids the three
words the generator itself emits into those scopes — a model called `diagnostic`, `terminate` or
`process` would collide with a method or with the namespace alias beside it — while the **registry
key stays the author's own name**; only the class is renamed. It does **not** check that the
author's code is valid C++ — that is the compiler's
job, and doing it here would mean writing a second C++ front end that disagrees with the first.

**Two deviations, recorded rather than hidden:**

1. State variables and temporary variables are both emitted as members, so a temporary survives an
   invocation when the model says it should not. Making it so needs a reset the process calls on
   entry, which belongs to 3.3 because only there is there a process to call it.
2. `diagnostic()` and `terminate()` are emitted as ordinary methods. `process::Process` has no
   virtual for either, so nothing calls them yet; 3.3 is where they get wired.

**Verified** on this machine, Debug with ASan and UBSan: 17 cases in
`sim/modules/process/tests/test_generate.cpp`, and the suite passing at 87 cases / 3897 assertions.
Separately and by hand — not as a test, because it needs a toolchain — the unit emitted for a model
with something in all six blocks was compiled by GCC 15.2.0 against the real headers with
`-Wall -Wextra -Werror`, to confirm that the text is not merely as expected but is C++. It compiles
clean.

The `#line` claim was then checked the only way it can be: by breaking the author's code on
purpose. A syntax error introduced into one transition's condition block was reported by the
compiler as

```
my_mac.nlm/tr_again.cond: In member function 'bool …::tr_tr_again_cond()':
my_mac.nlm/tr_again.cond:1:16: error: expected primary-expression before ';' token
```

and a second error, put in a *state's* enter block instead, as

```
my_mac.nlm/idle.enter:1:3: error: 'seen$' was not declared in this scope; did you mean 'seen'?
```

— which block, which line of it, which column. That is the whole of the input 3.4 needs, and it
exists today rather than being hoped for.

### 3.3 Compile and load

Invoke the system C++ compiler to produce a shared object, `dlopen` it, and take a factory from one
`extern "C"` entry point. Cache on a hash of (emitted source, compiler identity, flags) so that a
model whose code did not change is not rebuilt. Determinism of the run is unaffected: the artefact
is a function of the model, and the kernel calls it at instants it already scheduled.

### 3.4 Diagnostics in the editor

Parse the compiler's output, map file and line back through the `#line` map to the block and offset
the user typed in, and show it on that state or transition. **This stage decides whether the feature
is a product or a demonstration.** A compiler error that arrives as a wall of text about a generated
file the user never saw is not usable; the same error attached to the state whose enter block has
the typo is. It is listed as its own phase for that reason and must not be folded into 3.3.

### 3.5 Creating models

`AddProcessModel`, `AddNodeModel`, `AddPacketFormat`, with the delete and rename forms, in
`sim/ui/core`, validated the way every other command in that layer is: refusing exactly what the
loader refuses.

### 3.6 The code editor: a block is opened, read and changed in its own window

Observed on the reference: choosing a block opens a **separate window** holding only that block's
text. Its title is the path to what is being edited — model, then state, then which block — it
carries its own File and Edit menus and an options menu, a small toolbar for undo, redo and the
clipboard, a line-number gutter down the left, colouring that distinguishes comments, literals,
keywords and called names, and a status bar showing which line the caret is on. The state diagram
stays open behind it, and more than one block can be open at a time.

**We do the same**, and the window's shape is not decoration:

- a block is edited *against* the diagram, not instead of it — the author needs to see which state
  they are typing into;
- the blocks of one model are edited together. An enter block and the function block holding the
  helper it calls are one thought; a single editor that had to be closed between them would make
  the author save, close and reopen to read their own helper;
- the title carrying model, state and block is what keeps several open windows apart.

What this needs that `sim/ui/core` does not have today:

- **A code buffer with its own undo stack, separate from the model's.** Typing must not push four
  hundred entries onto the `Command` stack that owns the document. The block reaches the model as
  **one** command — `SetStateCode`, `SetTransitionCode`, `SetModelBlock` — when the editor commits;
  character-level undo lives inside the editor and never touches the document. This is the same
  separation the project canvas already makes for a drag, arrived at for the same reason.
- **A lexer, and only a lexer.** It classifies comments, string and character literals, numbers,
  keywords and identifiers followed by `(`. It is not a parser and must never be one: if it is
  wrong, text is coloured wrongly, and that is the whole of the damage it can do.
- **An `EditError` for committing into a hole.** A state can be deleted in the diagram while an
  editor on its enter block is open. The commit is refused and says which state went. It does not
  silently recreate it, and it does not discard the text without saying so.

The window is Qt and lives in `sim/ui/app/process`. The buffer, the undo stack, the lexer, the
commit rule and the error cases are Qt-free, live in `sim/ui/core`, and are tested headlessly —
which is what keeps the rule in `CONTRACT.md` intact and keeps the editor's logic testable without
a display.

## 4. What this costs, stated before it is paid

- **A C++ compiler becomes a runtime requirement** of the authoring half of the product. The
  simulator itself keeps building and running without one; a document whose models carry no code
  keeps working.
- **The user's code runs inside the simulation process.** It can therefore crash the simulator, and
  it can break determinism — by reading a clock, by iterating a container in pointer order, by
  reading uninitialised memory. The reference has exactly this property. The decision to accept it
  is deliberate and belongs in writing here rather than being discovered later; what mitigations are
  worth it (a determinism lint over the emitted unit, a guard page, running the compile in a
  sandbox) is **not settled** and should be decided with a measurement, not an argument.
- **Compile latency** enters the edit loop. A process model is small and a warm compiler should cost
  about a second, but that is a guess and is marked as one: it must be measured on this machine
  before any figure is quoted, the way every other figure in these documents is.

## 4a. The geometry decision is REVERSED: positions are stored in the model

Both editors in this product compute their geometry — the node editor lays modules out in bands by
kind, the process editor runs a breadth-first layering over the states — and neither lets anything
be dragged. That was decided deliberately, and `ui-node.md` section 3 and `ui-process.md` section 3
each argue it at length and price the alternative honestly.

The authoring path removes the premise those arguments rest on. Both of them turn on the same
fact: *the document format carries no geometry, and no model in existence has a coordinate.* That
was true of a product whose models all ship inside it. It stops being true the moment a user can
create a node model, because from then on the models that exist are the ones a user arranged.

Observation of a real model shows the size of the problem. A 64-port Ethernet switch node model in
the reference library holds on the order of three modules per port plus a shared switching
processor — close to two hundred modules — arranged by hand into a readable fan, with the ports
down both sides and the streams converging on the centre. A computed band layout over two hundred
modules produces a band two hundred wide. The diagram would be correct and unreadable, and no
improvement to the band algorithm rescues it: which port belongs next to which is knowledge the
model does not carry and the author does.

**The decision, taken 2026-12-14: module and state positions are stored in the model, and the
existing computed layout becomes the starting arrangement for a model that has none.**

Both halves of that sentence carry weight.

- *Stored.* `model::Module` and `process::StateDef` gain a position. Moving one is a command —
  `MoveModule`, `MoveState` — in `sim/ui/core`, one undo entry per drag, coalesced over the drag
  the way the project canvas already coalesces a node move.
- *Starting arrangement, not fallback.* `ui::layout_of_node_model` and `ui::layout_fsm` are not
  deleted and do not become dead code. They are what a newly created model is given, once, at
  creation, and they remain the answer for a model read out of an older document that carries no
  positions — which is then written back with the positions it was given. There is never a model
  being drawn whose geometry is unknown.

The costs are exactly the ones the two geometry sections already priced. They are now accepted:

- **The format gains presentation.** A node model file stops being purely structural. This is what
  the reference does. The alternative that keeps the format clean — a sidecar keyed by model and
  module name — was priced in `ui-node.md` and costs more, because then a rename or a delete has to
  keep two files in step or leave an orphan behind.
- **Canonical bytes change.** The writer's rule that one model always produces one byte sequence
  still holds; what changes is that those bytes now carry coordinates, so a document written by
  this build differs from one written before it even when nobody dragged anything. That is a
  version bump, handled the way `fsm_version` 2 is handled in 3.1: read the old, write the new.
- **The views regain the guards they were spared.** A coordinate that came out of a document can be
  NaN, infinite or absurd. The project canvas already carries three guards for precisely this, and
  they are the template for what the node and process views now need. The work is not of an unknown
  shape.
- **Two documents must be corrected rather than left to contradict this one.** `ui-node.md`
  section 3 and `ui-process.md` section 3 state that a module cannot be dragged and that the layout
  is a pure function of the model. Both now carry a note at the head of that section saying they
  are superseded here. What they say about *how* the computed layout works stays accurate and still
  applies, because that layout still runs.

This is recorded in the authoring design rather than in the UI documents because authoring is its
cause. It is not a change of taste about editors; it is the consequence of letting a user build
models large enough that no automatic arrangement can serve them.

## 5. Clean room

Nothing here was copied. The block set, the pipeline and the external-compiler requirement are
behaviour observed on the reference installation and described in our own words; the file format
below the observation is not reproduced, the generator's output is our own design against our own
`process::Process` and `Bindings`, and no symbol of the reference's API appears in it. Study notes
stay outside the repository under `~/netlab-oracles/`.

## 6. What is NOT settled

1. ~~Whether the declaration blocks are four or fewer.~~ **Closed 2026-12-14.** Settled twice
   over: the reference has six (section 2), and all six are adopted, with the reason each is
   needed, in section 3.1.
2. Whether a transition condition should be an expression rather than a statement block.
3. What happens to a document whose models carry code when it is opened where no compiler exists —
   refuse the run with a clear reason, or run the models that need no compilation.
4. Whether the compiled artefact is cached inside the document or beside it.
5. Everything in section 4's second and third bullets: the mitigation set, and the latency.
6. Inside the geometry decision of 4a, which settles *that* positions are stored but not these:
   what a coordinate's unit is, and whether it is clamped on read or on write; whether a position
   is optional per module — so that a module added to an arranged model is placed by the layout
   engine while its neighbours keep theirs — or required for all or for none; and whether the
   editors keep an explicit "arrange automatically" command that throws the stored positions away.
7. Inside the editor of 3.6: it commits a block "when the editor commits", and which gesture that
   is — closing the window, losing focus, an explicit apply, or all three — is not decided. It is
   the difference between an editor that loses an author's work and one that does not, so it is
   listed here rather than left to whoever writes the widget.
8. The reference's own generator was not run. The VM's command relay stopped on 2026-12-12 at
   11:57 and this design did not need it, but a measurement of what the reference emits — and of how
   long it takes — is still owed before any claim of 1:1 on the authoring path.
