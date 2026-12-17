# `ui::core` — the interface's rules, with no Qt in them

Status: implemented, 2026-12-11. Library `netlab_ui_core`, directory `sim/ui/core`, test
executable `netlab_ui_core_tests` (one ctest suite). The layer this document describes is the one
`sim/docs/spec-ui.md` section 2 puts underneath the widgets, and section 5 item 1 asks for first.

## 1. What this layer is for

Everything the desktop interface *decides* lives here, and nothing it *draws* does. There is no
`#include` of Qt anywhere under `sim/ui/core`, and the default build (`-DNETLAB_BUILD_UI=OFF`)
does not even look for Qt: the library is in the ordinary build and the ordinary `ctest` run.

That is not tidiness. It buys three things:

1. **Every rule is tested headless, under the same sanitizers as the engine.** ASan, UBSan,
   `-Wconversion -Werror`, and a test that can answer "what is at (120, 40) in the subnet
   `campus`?" without a display.
2. **A defect in what an edit DOES can never hide behind the widget that did it.** If a delete
   loses a link's position, the test that catches it is a model comparison, not a screenshot.
3. **The document is the model.** `model::Model` is what a project holds, `model::io` is what
   reads and writes it, and this layer adds no second representation of a network. The thing on
   screen is the thing that is saved, and the thing that is saved is what the simulator runs.

What it is responsible for:

| piece | header | what it owns |
|---|---|---|
| the document | `document.hpp` | the model, its path, modified state, the undo stack, continuous validation, the selection |
| the command stack | `command.hpp` | `Command`, `EditError`, the invariant that a refused command changes nothing |
| project edits | `commands.hpp` | nodes, links, subnets, attributes |
| definitions | `definition_commands.hpp` | making, removing and renaming process models, node models and packet formats |
| node-model edits | `node_model_commands.hpp` | modules, their kinds and process models, the wiring |
| process edits | `fsm_commands.hpp`, `fsm_codec.hpp` | states, transitions, the evaluation order, and the state-table encoding |
| packet-format edits | `packet_commands.hpp` | the field list, the widths, the ruler |
| scenario edits | `scenario_commands.hpp` | seed, duration, overrides, statistic selection |
| selection and hit-testing | `selection.hpp` | what is selected, and what is at a point |
| the palette | `palette.hpp` | what can be placed, from the document and from libraries |
| the run driver | `run_driver.hpp` | starting, watching, cancelling a simulation in another process |

## 2. Commands

Every change to the document goes through a `Command` with `apply(Model&)` and `revert(Model&)`.
The app layer holds a `const Model&` and a `Document`; it never mutates a model.

Two invariants, and the tests are written against both:

* **A command that returns anything but `EditError::Ok` leaves the model exactly as it found it.**
  A half-applied command is what makes an undo stack lie. `test::refused()` checks it by
  comparing the whole model after a refusal.
* **`apply` then `revert` compares equal to what it started as.** `model.hpp` defaults
  `operator==` on every structure, so "equal" means every field of every object in every list,
  *in order* — the strong form, which catches an undo that restores a deleted entry to the end of
  a list instead of to the position it held. `.nlm` is written canonically, so two models that
  differ only in list order are not equal, and an undo that gets the order wrong produces a
  document that no longer matches the file it was loaded from.

**A gesture is one edit.** `MoveNode::merge` collapses a stream of moves of one node into one
undo entry, and until this branch nothing could reach it: `Document::run` never collapsed
anything, so a canvas issuing a move per mouse event produced one undo step and one
`model::validate` per event. `Document::run_coalescing` is the way in - `Command::absorb` is the
virtual behind it - and it is a separate entry point on purpose: only the caller knows where a
gesture begins, and two deliberate drags of one node a minute apart are two edits. A canvas calls
`run` for the first move of a drag and `run_coalescing` for the rest.

**What a command costs to keep.** `Command::footprint()` is a rough number of bytes a command is
holding on to so that it can revert itself; a command that does not override it is taken to be
small, which nearly all of them are. The document adds it up and keeps the history inside
`history_budget()` (`kDefaultHistoryBudgetBytes`, 256 MiB), forgetting its **oldest** edits when
that is exceeded and reporting how many in `history_forgotten()`. It exists because the sizes are
not comparable: `MoveNode` remembers two doubles, and an FSM command remembers a process model's
whole previous state table, measured at 334 KiB on a 200-state machine - 334 MB of an editor's
memory per thousand edits, growing without end. An editor that forgets this morning's edits after
an afternoon of work is ordinary; one that runs out of memory because of them is not. Section 9.

### 2.1 Why edits are refused, and why most are not

`EditError` says what a refused edit means:

| value | meaning |
|---|---|
| `NoSuchObject` | the object named is not in the model |
| `NameInUse` | a sibling of the same kind already has that name |
| `NameInvalid` | empty, longer than `kMaxNameLength`, or carrying a control character — three of the four things the validator's `check_name` requires. The fourth, valid UTF-8, is left to the document's validation rather than made to swallow a keystroke |
| `EndpointInvalid` | a link whose endpoints are the same object |
| `WouldCycle` | a subnet inside itself; a packet format that would contain itself |
| `IndexOutOfRange` | a stream index or a list position outside what the object has |
| `KindInvalid` | this kind of module or field cannot do what the edit asks |
| `InUse` | something else still refers to it, and the edit would leave that dangling |
| `ValueInvalid` | a width, a duration or a statistic mode outside what the format can carry |
| `DefinitionInvalid` | the whole definition offered — a process model, a node model, a packet format — carries something the file format refuses. The command's `problem()` says what, in the loader's own words and with its own path (`attributes[1].enum_values: enum needs at least one value`), because the check *was* the loader's: section 2.2 |
| `DuplicateDefault` | a state may have only one default transition out of it |

The rule for *what* is refused: **a command refuses what the format or the engine refuses, and
nothing else.** It does not refuse a model that is merely incomplete. A link cannot be drawn
before the node it ends on exists; an override is typed before the attribute it names is
promoted; a node model is wired up over several minutes. So validation is continuous
(`Document::validity()`, recomputed after every command through `model::io::validate`) and the
document is allowed to be invalid while it is being built. Refusing those edits would make the
tool unusable; reporting them is the whole of section 3.2 of the specification.

Where this layer refuses something the *loader* would accept, it is the engine's rule rather
than taste. Note that the loader cannot see inside a `state_table` at all - it is an opaque
`Value` tree to `model::validate` - so every refusal in `fsm_commands.hpp` is in this category by
construction; the three worth naming are:

* **A second stream out of one output index** (`Connect` → `InUse`).
  `netmodel`'s `Network::add_stream` reports `Errc::Duplicate` for it, so a node model
  holding two cannot be instantiated — and the loader's validator does not catch it. A
  destination index is *not* exclusive, because the engine accepts several streams arriving on
  one input index, and this layer accepts what the engine accepts.
* **Deleting the state a machine starts in** (`DeleteState` → `InUse`) while other states
  remain. The alternative is choosing a new initial state on the user's behalf.
* **A second `default` transition out of one state** (`AddTransition`,
  `SetTransitionCondition` → `DuplicateDefault`). `FsmEngine::compile` refuses exactly this
  ("state '<s>' has two defaults"), so the second one would make the machine uncompilable while
  looking like an ordinary edit in a numbered list.

### 2.1.1 What a delete owns, and what a rename remembers

Two rules that are not obvious from any single command, and that a review of this layer found
broken:

**A delete owns every reference that would otherwise dangle, not only the obvious one.** A node
is referred to by the links that end on it *and* by the scenario overrides that target it; a
link is referred to by overrides too. `model::validate` refuses an override of an object the
model does not hold ("unknown node", "unknown link"), so a delete that took the links and left
the overrides turned one ordinary edit into an invalid document whose only repair was to find
the override by hand, in a scenario the user may never have opened. `DeleteNode` therefore
sweeps the overrides of the node *and* of every link it takes with it, in one pass per scenario
so that the recorded positions are positions in the list as it was, and `overrides_removed()`
reports the cost. Statistic selections are deliberately NOT swept: a selection's `scope` is a
pattern, the format allows one that names nothing, and a dangling scope is valid and harmless.
That is not an argument from the format alone: `netmodel`'s own entry point is
`Network::request_vectors(std::string owner_pattern, std::string name_pattern)` and the
statistics layer matches both, so a selection whose scope names nothing collects nothing and
costs nothing, while a scope written to match objects the user has not created yet is one a
delete must not take away. The contrast with the overrides is the whole reason the two are
treated differently: an orphaned override made the document INVALID and unsaveable, where an
orphaned scope leaves it valid. The frame's own test
(`sim/ui/app/frame/tests/test_editor_contract.cpp`) asserts both halves, so a later change that
decides to sweep selections after all has to come through that case and say why.

**A rename undoes the references it wrote, not the ones that match its new name.** `RenameNode`
records the position of every reference it rewrote - link end, override, statistic scope - and
the undo rewrites exactly those. Matching by name a second time is a different operation: a
document may legitimately already hold a reference that says the new name (a statistic scope
need not name a node at all, and an override naming a node that is not there is a state an
editor passes through), and a name-matching undo captured it too and pointed it at the old
object. That is silent data loss in the one place it matters most, because an override carries
the value a scenario runs with.

### 2.1.2 The author's code while it is being EDITED: a second, smaller history

Three pieces of this layer exist only for the code editor of
`sim/docs/model-authoring.md` section 3.6, and they are here rather than in the widget for the
reason everything else here is: a rule a test can check without a display.

| piece | header | what it owns |
|---|---|---|
| the code buffer | `code_buffer.hpp` | one block's text, the caret, and **its own** undo stack |
| the lexer | `code_lexer.hpp` | which bytes of that text are a comment, a literal, a number, a keyword or a called name |
| the block, and committing it | `code_block.hpp` | which block a window is open on, its text, the ONE command that commits it, and which gesture commits |

**`CodeBuffer` is a second undo stack and that is deliberate.** `Document`'s stack owns the
project; a block reaches it as one command when the editor commits. Between commits, typing pushes
a `CodeChange{pos, removed, inserted}` onto the buffer's own stack, consecutive keystrokes at one
place merge into one entry, and a newline or a deliberate `break_run` (a caret moved by hand, a
commit, the window losing the focus) ends the run. A new edit discards the redo branch; the budget
is bytes (8 MiB by default), the oldest entries are forgotten first, and the newest entry is never
forgotten — a buffer that could not undo the keystroke just typed would be worse than one over
budget. It is a `std::string` and a vector of spans, not a rope: an author block is tens of lines
in the reference's own library and 270 on the largest state of its Ethernet MAC, so a splice per
keystroke is microseconds.

**`CodeBlockRef` names its block**, as every selection in this layer does: the process model's name
and the state's name. A transition has no name to carry, so it is held by index **and** by
`transition_fingerprint` — its endpoints, condition and executive — and `commit_code_block` refuses
when the index no longer points at that transition. `transition_arrow` / `arrow_of_fingerprint` are
the weaker identity a code window is REBOUND by, so that renaming a condition does not orphan a
window open on the same arrow.

**`commit_code_block` refuses a commit into a hole, and names what went.** A state can be deleted
in the diagram while a window on its enter block is open; the refusal is `NoSuchObject` with a
message naming the state, because the command's own answer cannot say which name it did not find.
The caller keeps the window open and the text in it.

**The commit rule is two functions, not a habit.** `commits_on(CommitTrigger)` is true for
`Apply`, `FocusLost` and `WindowClosing`; `proceeds_after_refusal` is false for all three. That is
open item 7 of the authoring design, decided and argued there.

### 2.1.3 What a compiler said, as places in the author's code

`diagnostics.hpp` and `model_compile.hpp` are phase 3.4 of the authoring design, and they are in
this layer for the same reason: *where* a diagnostic belongs is a rule.

`parse_compiler_output` reads a compiler's text into `RawDiagnostic{file, line, column, severity,
message, context}` — defensively, because compilers do not document their output and change it
between releases. `map_diagnostics` places each one against the `process::LineMap` the generator
produced: a file name that is a block's `#line` tag is that block, and the line the compiler quoted
is already the author's own. **A diagnostic whose file is not one of ours is kept and marked "not
in your code"**, never dropped; output nothing can be read out of becomes one fatal diagnostic
carrying that text; the whole thing is capped (500 diagnostics, 40 context lines, 4000 characters a
message) and a capped set says so. `DiagnosticSet::{for_block, worst_for_state,
worst_for_transition}` are the three questions a window and a diagram ask.

`compile_model_code` is the `Compile` action's whole implementation: decode, generate (for the
map), compile through `process::compile_model`, place the output, and run the determinism lint
beside it. It **never loads**: `load_model` registers a model in a registry that keeps the first
registration of a name and never unloads, which an editing session must not do once per compile.

### 2.1.4 Where a delete cascades, and where it refuses

Added with the creation commands (section 3.5 of `sim/docs/model-authoring.md`), because a
definition is the first thing in this layer whose delete could reach into an editor the user is not
looking at. The rule the layer now holds to, both halves of it:

**A delete cascades INSIDE the editor the gesture happened in.** `DeleteNode` takes the links that
end on the node; `DeleteModule` takes the connections that end on the module and clears the link
endpoints that named it; `DeleteState` takes the transitions into and out of the state. In each of
those the user is looking at what the delete costs, and the command reports it
(`links_removed()`, `connections_removed()`, `endpoints_cleared()`).

**A delete REFUSES when what refers to it lives somewhere else.** `DeleteProcessModel`,
`DeleteNodeModel` and `DeletePacketFormat` answer `InUse` while anything names the definition, with
`blocked_by()` naming the first referrer in words ("the module 'proc' of node model 'station'") and
`references()` counting them all. The alternative was considered and refused: a cascade would have
to edit documents out of sight of the gesture, and in two of the three cases it could not even
leave a valid document behind. A module that runs a process model cannot simply have the
reference cleared — the validator requires a processor to name one — so the cascade would have to
delete modules or change their kinds; a `Packet` field cannot have an empty `format_ref` at all, so
the cascade would have to delete fields of other headers; and deleting a node model would mean
deleting every node built from it with its links and its scenario overrides, which is a canvas-wide
edit (`DeleteObjects`) that a user asks for on the canvas where they can see it. Refusing is one
step away from what the user wants and loses nothing: change what refers to it, then delete.

This is the same judgement `SetModuleKind` already made for `InUse`, and the same one `DeleteState`
made for the initial state: where the choice belongs to the user, the command says what is in the
way instead of choosing.

### 2.2 The catalogue

Project editor (`commands.hpp`, written in the first commit of this layer):

| command | what it touches | note |
|---|---|---|
| `AddNode`, `DeleteNode`, `MoveNode`, `RenameNode` | `Model::nodes` | `DeleteNode` takes the links that end on the node, and the scenario overrides that name the node or any of those links, and restores all of them at their positions; `MoveNode::merge` can collapse a drag into one undo entry, but the document does not call it (see section 8); `RenameNode` follows into links, overrides and statistic scopes |
| `AddLink`, `DeleteLink` | `Model::links` | `DeleteLink` takes the scenario overrides that name the link |
| `AddSubnet`, `MoveSubnet`, `Reparent` | `Model::subnets`, the `subnet`/`parent` of what moves | `Reparent` walks the parent chain, so a subnet cannot be moved below itself; `MoveSubnet` is `MoveNode`'s shape for a subnet icon, collapse of a drag included (added by the canvas, `sim/docs/ui-canvas.md` 6) |
| `DeleteObjects` | `Model::nodes` and `Model::links` together | the delete of a SELECTION, as one command: a `DeleteLink` for each named link and then a `DeleteNode` for each named node, reverted backwards so every entry returns to its own index. A name the model does not hold is skipped; nothing named being there at all is `NoSuchObject` with the model untouched. It exists because a command per object costs the whole document's price per object - a revalidation, a prune and a notification to every editor - which is minutes for a sheet-sized selection (added by the canvas's cost review, `sim/docs/ui-canvas.md` 3.6 and 8.2) |
| `SetAttr`, `ClearAttr` | the `attrs` of a node or a link | |

Definitions (`definition_commands.hpp`, section 3.5 of `sim/docs/model-authoring.md`):

| command | refuses |
|---|---|
| `AddProcessModel`, `AddNodeModel`, `AddPacketFormat` | a name the format cannot carry (`NameInvalid`); a name the document already uses for a definition of that kind (`NameInUse`); and anything in the definition itself that the loader refuses (`DefinitionInvalid`, with `problem()`) |
| `DeleteProcessModel` | `InUse` while any module of any node model runs it — `blocked_by()` names the module and its node model, `references()` counts them |
| `DeleteNodeModel` | `InUse` while any node is built from it |
| `DeletePacketFormat` | `InUse` while a field of another header carries it or a process model names it; its own fields are not counted, so a format that (invalidly) carries itself can still be removed |
| `RenameProcessModel` | a taken name — and it follows into every module that runs it **and into the name inside its own state table** |
| `RenameNodeModel` | a taken name — and it follows into every node built from it |
| `RenamePacketFormat` | a taken name — and it follows into the `format_ref` of every field that carries it and into every process model that names it |

* **The definition itself is validated by the loader, not by a copy of its rules here.** A creation
  command takes a whole definition, so it can be handed an enum attribute with no values, a 37-bit
  float, or a module of a kind that cannot run the process model it names. Restating all of that
  would be a second copy of the format's rules, and the copy in `packet_commands.cpp` already has
  to be kept in step by hand. So each `Add` calls `model::validate_process_model`,
  `model::validate_node_model` or `model::validate_packet_format` — added to `sim/modules/model` by
  this change and implemented by the very functions `model::validate` runs over a document, so
  there is one copy of each rule and it is the loader's. `problem()` carries the loader's own path
  and wording, which is strictly more than an `EditError` value can say. `tests/test_definition_commands.cpp`
  asserts both directions: a refused definition is one `model::validate` refuses when it is put in
  the document by hand, and an accepted one leaves a document that validates (and, in one case,
  that writes and loads back equal).
* **A rename answers for the name it writes; an add answers for everything it introduces.** So a
  rename checks only `detail::check_name` (which is deliberately blind to UTF-8, so a half-typed
  name is reported by continuous validation rather than making a keystroke disappear), while an add
  runs the loader's whole check, non-UTF-8 name included. Running the definition validator on a
  rename would refuse the rename because of a problem elsewhere in a definition the user is
  part-way through building.
* **A rename onto the name it already has is `NothingToDo`**, not `Ok`: a dialog whose text was not
  changed before OK was pressed is not an edit, and `Ok` would cost an undo entry, the redo branch,
  the modified flag and a revalidation for it. The older `RenameNode` and `RenameModule` still
  answer `Ok` there (section 8 item 13).
* **A process model's name is also inside its own state table**, and a rename moves it there too
  (`retarget_fsm_model`, `fsm_codec.hpp`). This is not tidiness: `process::load_model` registers an
  authored model under `FsmDef::model` and `netmodel` instantiates a module by looking its
  `process_model` up in that registry **by name**, so a rename that left the table saying the old
  name would produce a document that validates, saves, loads — and whose module finds no model at
  run time. Nothing the loader checks could catch it, because a state table is an opaque `Value`
  tree to `model::validate`. The field is edited in place rather than through a decode and a
  re-encode, so a table this build cannot decode still gets its name moved and a version-1 table is
  not silently rewritten in the version this build writes by an edit that was only asked to
  move a name.
* **`AddProcessModel(name)` writes a state table rather than leaving the default empty compound**,
  for the same reason: an empty compound decodes to an empty `FsmDef` whose `model` is the empty
  string, and the first `AddState` on it re-encodes exactly that — so a model authored from scratch
  would register itself under no name at all. See section 8 item 16 for the half of this that is
  still open.
* There is **no `AddLinkModel`**: `ImportLinkModel` puts one in the document and section 8 item 5
  still holds, a link model being a form over four scalars rather than an editor.

Node editor (`node_model_commands.hpp`):

| command | refuses |
|---|---|
| `AddModule` | a taken name; a processor with no process model; a transmitter/receiver/sink with one; a process model that is not in the document |
| `DeleteModule` | — it cascades: the connections that end on the module go with it, and every link endpoint that named the module is cleared (the link stays, because a link with no named port is valid and a link naming a module that is gone is not). `connections_removed()` and `endpoints_cleared()` say what it cost; all of it comes back on revert |
| `RenameModule` | a taken name — and it follows into the connections *and* into the `a_module`/`b_module` of every link whose node is built from **this** node model, which is tested against a second node model with a module of the same name |
| `SetModuleKind` | a kind that cannot source or sink the streams already wired to the module, that cannot hold the process model it already has, or — `InUse` — that is not a transmitter or a receiver while a link names the module as its port, which is the only thing `Link::a_module` may be |
| `SetProcessModel` | an unknown process model; a kind that may not have one; clearing a processor's |
| `SetModuleAttr` | — the module form of `SetAttr` (a module needs the node model's name as well as its own, which is why it is not another `SetAttr::Target`) |
| `Connect` | see 2.1; plus statwire rules (both statistic names required, indices must be 0) and stream rules (no statistic names, indices 0..65535) |
| `Disconnect` | — restores the connection at its position |
| `MoveModule` | a non-finite coordinate (`ValueInvalid`, which is what the validator says of one too); a finite one is clamped to `kLayoutCoordLimit`. `NothingToDo` only when the module is already *placed* at that point: placing an unplaced module where it happened to be drawn is a real edit. `absorb` makes one drag one undo entry, keeping the position the drag started from |
| `ArrangeNodeModel` | — stores `computed_module_positions` for every module, and records each previous position *and whether there was one*, so the revert restores "unplaced" as faithfully as a coordinate |

Process editor (`fsm_commands.hpp`): `AddState`, `DeleteState`, `RenameState`, `SetStateForced`,
`SetInitialState`, `AddTransition`, `DeleteTransition`, `SetTransitionCondition`,
`SetTransitionExecutive`, `ReorderTransition`, `MoveState`, `ArrangeFsm`, and the three the code
editor commits through — `SetStateCode`, `SetTransitionCode`, `SetModelBlock`.

* **Declaration order is evaluation order.** `FsmEngine` takes the first transition out of a
  state whose condition is true and counts the ties it saw (`ambiguous_transitions`) without
  complaining. So `AddTransition` *appends* — the only position that cannot change what an
  existing machine does — and `ReorderTransition` is how the order is changed on purpose. It is
  its own inverse: moving a transition from `to` back to `from` restores the order.
* Transitions are addressed by **position**, not by name: a name is optional in `FsmDef`, and a
  command that took a name could not delete the second of two unnamed transitions.
* A condition and an executive are **text**. The specification's note on the eventual code path
  says the first wave must not assume an executive name is a C++ identifier chosen by a
  programmer, because once a user types them they will not be. Nothing here parses them; a test
  sets a condition to `a packet has arrived (and the queue is empty)` and requires it to survive.
* `DeleteState` removes the transitions into and out of the state (a dangling endpoint is
  `FsmErrc::UnknownState` at compile time) and the undo puts them back in the positions they
  held, which the test checks entry by entry rather than by count.
* A second `default` transition out of one state is `DuplicateDefault`, which is what
  `FsmEngine::compile` reports for it.
* `MoveState` and `ArrangeFsm` (2026-12-17, `sim/docs/model-authoring.md` 4a) are `MoveModule`'s
  and `ArrangeNodeModel`'s shape for a state. One difference matters, and it is the same one the
  code commands below are built around: an `FsmCommand` reverts by restoring the **whole previous
  state table**, measured at 334 KiB on a 200-state machine (9.2), so `MoveState::absorb` is not
  only about the undo menu — without it a drag would keep one state table per *mouse event* in the
  history. `test_fsm_commands.cpp` asserts that thirty coalesced moves leave the history exactly
  the size one move left it.
* **The author's own code is three commands, and each of them is a whole block as ONE undo entry.**
  `SetStateCode` (a state's enter or exit body), `SetTransitionCode` (a transition's condition or
  executive body) and `SetModelBlock` (one of the six model-wide blocks) exist because a code
  window must not push a `Command` per keystroke onto the stack that owns the project — each FSM
  command carries the process model's whole previous state table, measured at 334 KiB on a
  200-state machine, so four hundred keystrokes would be 130 MB of history for one block. The
  character-level history lives in `CodeBuffer` instead (section 2.3). A block that is set to the
  text it already holds is `NothingToDo`; the wrong kind of block for the command is
  `KindInvalid`; a state or a transition that is not there is `NoSuchObject` / `IndexOutOfRange`.
  Nothing in them parses the text, for the same reason nothing else in this product does.
* `SetModelBlock` normalises exactly one thing, and says so in its header: `state_vars` and
  `temp_vars` are a list of declarations, one per entry, so the lines of the text that hold
  nothing but whitespace are dropped. `SetModelBlock::normalised` is that function, exposed so a
  window can show what the document will hold.

Packet format editor (`packet_commands.hpp`): `AddField`, `DeleteField`, `SetFieldWidth`,
`SetFieldType`, `ReorderField`, plus the free function `format_width`.

* The widths are the validator's: integer 1..64 bits, float 32 or 64, bytes a multiple of 8 up to
  2²⁴ (0 = variable), packet exactly 0 with a `format_ref`. A command that let a user build a
  37-bit float would be an edit whose only effect is a document that cannot be saved.
* `SetFieldType` **carries the new width and the `format_ref` with it**, because no width is legal
  for every type: a command that changed the type alone would have to refuse most of the changes
  a user wants or invent a width behind their back. A default value that belonged to the old type
  is dropped (and comes back on revert).
* A `Packet` field that would make a format contain itself, directly or through other formats, is
  `WouldCycle`.
* `format_width` is the ruler: the sum of the fields with a carried format counted as its own
  width, reporting `variable` when a variable-length bytes field is in there and `cyclic` instead
  of recursing for ever on a cycle the editor is holding between two commands. The ruler is the
  point of the editor: a user who can see that their header is 37 bits will not ship one.

Scenario editor (`scenario_commands.hpp`): `SetScenarioSeed`, `SetScenarioDuration`,
`AddOverride`, `DeleteOverride`, `SetStatSelection`.

* An override's identity is the triple (target kind, target, attribute) — the validator refuses
  two of the same — so `DeleteOverride` addresses one that way rather than by a list position a
  later edit can move. Changing a value is a delete and an add, which is also what the undo menu
  then says.
* `SetStatSelection` inserts or overwrites the entry for a (scope, name) pair in one command,
  because on screen there is one row with a mode on it. Two commands would be describing the data
  structure rather than what the user did.
* A duration of zero or less is refused; a seed of zero is not (it is a seed like any other).

Palette (`palette.hpp`): `ImportNodeModel`, `ImportLinkModel` — see section 5.

## 3. The seam: `FsmDef` ⟷ `ProcessModel::state_table`

`model::ProcessModel::state_table` is an opaque `Value` tree, by design: the document format was
fixed before the FSM engine existed and must not change every time the engine's table grows a
field. `process::FsmDef` is what the engine compiles. **The encoding between them is this
layer's, it is in one place (`fsm_codec.hpp`), and it is round-trip tested both ways.**

The state table is a compound with these fields:

| field | kind | from |
|---|---|---|
| `fsm_version` | Int | `kFsmEncodingVersion` = **3**; `kFsmEncodingVersionMin` = 1 |
| `model` | String | `FsmDef::model` |
| `initial` | String | `FsmDef::initial` (empty = the first state) |
| `doc` | String | `FsmDef::doc` |
| `subqueue_count` | Int | `FsmDef::subqueue_count` |
| `states` | List of compound | `{name, forced, enter_exec, exit_exec, doc}`, `{enter_code, exit_code}` from version 2, `{x, y, has_position}` from version 3 |
| `transitions` | List of compound | `{from, to, condition, executive, name}`, `{condition_code, executive_code}` from version 2 |
| `attributes` | List of compound | `{name, kind, int, double, string, units, doc, symbols}`, `symbols` a list of `{name, value}` |
| `state_vars` | List of String | `FsmDef::state_vars` |
| `temp_vars` | List of String | `FsmDef::temp_vars` |
| `intrpts` | compound | `{begsim, endsim, failure, recovery, interval_ps, priority, super_priority}` |

Decisions, each with its reason:

* **Every field is written, even at its default.** The encoding is then one shape, the decoder
  needs no "if absent" rules, and the same machine always produces the same bytes — which is what
  the canonical writer promises and what a diff of two saved documents depends on. The test
  `decode` → `encode` → compare the `Value` pins it.
* **Names are `String`, never `Enum`,** even where the value comes from a fixed set. The
  validator checks an `Enum` with `check_name`, which refuses the empty string, and an optional
  executive, an unnamed transition and an unset initial state are all legitimately empty.
  `FailMode` is the one fixed set and is written with the engine's own spelling through
  `process::to_string` / `process::fail_mode_from` (`"disabled"`, `"local only"`,
  `"network wide"`), so the two sides cannot drift apart.
* **An `AttrValue` carries its kind**, because it is a variant of int, double, string and `ObjId`,
  and all four survive the round trip (the `ObjId` case so that a table the engine wrote is not
  damaged by being edited, not because a user can type one).
* **An empty compound decodes to an empty machine.** That is exactly what a newly created
  `ProcessModel` holds (`state_table = Value::compound({})`): a process model with no machine
  drawn yet is not a corrupt one.
* **A version that should carry a field and does not is refused, not patched.** The encoding
  reads every version in `[kFsmEncodingVersionMin, kFsmEncodingVersion]`, and the fields a later
  version added come out **empty** in an older table — which is their meaning there: a version-1
  machine has no code written for it, and a version-2 machine is one nobody has arranged. What is
  *not* tolerated is a table that claims version 3 and is missing `has_position`, because that is
  not an old document, it is a damaged one. The same rule for version 2 and the code fields.
  `sim/docs/model-authoring.md` 4a is where the geometry half of this was decided; the headers
  in `fsm_codec.hpp` say which version added what, per field.
* **The decoder never throws and never partially fills.** It returns `FsmCodecError{path,
  message}` with the path in the same dotted form `model::Error::path` uses
  (`states[1].forced`, `intrpts.failure`), so a view can point at the field it refused. A table
  whose `fsm_version` this build does not know is refused rather than guessed at, and the FSM
  command that hit it reports `EditError::ValueInvalid` with `codec_error()` available.

**Why an FSM command's revert is different from every other command's.** Every other command
records the smallest thing it needs; an `FsmCommand` keeps the process model's previous
`state_table` verbatim and puts it back. Two reasons: the table is one value tree, so "verbatim"
is exact by construction and a deleted state's transitions come back in the positions they held
without anything being recomputed; and this layer does not author every table it edits — one
written by a later version of the encoding may hold fields this build does not know, and
restoring the bytes we were given cannot lose them while re-encoding a decoded machine could.
The forward direction is still explicit: each command edits a decoded `FsmDef` and says what it
refused, on a *copy*, so a refused edit cannot have touched the document at all.

The test that matters most for this seam is not the round trip but the one after it: a machine
that has been through `encode` and `decode` is compiled by `process::FsmEngine` and run, and the
executives it calls are checked in order — `init` (forced) runs and leaves, `idle` blocks, the
default transition is taken when the condition is false, and the first transition whose condition
is true wins when it is not.

## 4. Selection and hit-testing

Geometry over the model, not over a scene graph. `Subnet`, `Node` and `Link` already carry `x`
and `y`, so a position is a model fact and there is nothing for a view to own. Since 2026-12-17 a
`model::Module` and a `process::StateDef` carry one too (`sim/docs/model-authoring.md` 4a), in the
**same unit and the same centre convention** — `selection.hpp` holds `kLayoutCoordLimit`, the
limit a layout clamps a stored coordinate to for drawing and a move command clamps the coordinate
it writes, and `ui::LayoutMode`, which is how a caller asks `layout_of_node_model` or `layout_fsm`
for the computed arrangement rather than the stored one.

`ObjectRef` is `(kind, name)` — unique per kind in a `.nlm`, so it is a stable identity that
survives an edit to another part of a list, which a pointer or an index would not. `Selection` is
a sorted set of them with `add` / `remove` / `toggle` / `clear` / `contains`, plus `single()`
(the question a property sheet asks) and `prune(model)`. `Document` holds one, prunes it after
every command, undo and redo, and does not put selection changes on the undo stack: undoing a
click is not something a user asks for.

**The hit radii, and why they differ.** `HitParams` holds them in model units, and a view that is
zoomed passes them divided by its scale, so the target stays the same size in pixels. The rule
behind all three is that **the hit test measures the shape that is drawn**, so the shape is part
of what each number means and not only the size.

* `node_radius` **12** — a node is drawn as a *circle* about 24 units across, so this is the icon
  itself and the test is the straight-line distance to its centre. A click inside the icon is a
  click on the node and needs no tolerance added to it.
* `link_tolerance` **4** — a link is a line one or two units wide, far too thin to hit, so it
  needs real slack. It is deliberately *smaller* than the node radius: every link ends at a node,
  so a tolerance as wide as the icon would let the wire steal the clicks meant for the node, and
  the node is what a user clicks a hundred times more often.
* `subnet_radius` **16** — a subnet is drawn larger than a node because it stands for a whole
  network inside it, and it is drawn as a *square* — a container, not a thing — so this is the
  half-extent of that square and the test is each axis on its own, not the straight line. That
  was wrong until the canvas's fidelity review: measured as a radius, the four corners of the
  icon a user can see were not part of it, and a click 14 units out along both axes — inside the
  drawn box, inside its inner outline even, 19.8 away in a straight line — selected nothing at
  all. The two comparisons are written out rather than folded into a `std::max`, because
  `std::max(a, NaN)` is `a` and a subnet half of whose position is a NaN would then be clickable
  along the other axis. A view that draws a subnet some other way has to say so *here*; it may
  not carry a second hit test of its own.

**Precedence, not z-order:** nodes, then subnets, then links. A point object the pointer is
*inside* beats a line that merely passes nearby. `hit_test_all` returns the whole stack in that
order (sorted within a kind, so the answer never depends on the order the model holds its lists
in) and `hit_test` returns the front of it.

**Scope.** A canvas shows one subnet at a time, and `scope` is its name (`""` = the top level).
`representative_in(m, scope, node)` is the object a node is *drawn as* in that scope: itself when
its subnet is the scope, the ancestor subnet of the scope when it is deeper down, nothing when it
is elsewhere. That single rule decides the rest:

* `objects_of_scope` is the nodes of the scope, its child subnets, and the links whose two
  representatives are *different* objects of the scope. A link between two nodes of the same child
  subnet is internal to it and is drawn when the user descends, not here.
* A link that crosses scopes is drawn to the subnet icon, which is what a user sees and therefore
  what the hit test measures against.
* `position_of` takes the SCOPE it is asking about, and a link's position is the midpoint of the
  two objects it is DRAWN between. It did not, and that was a trap this layer held: see item 11 of
  section 8 and `sim/docs/ui-canvas.md` 3.3.
* `layout_of_scope` is the same answer for the whole scope in ONE pass - `objects_of_scope`'s
  objects, in its order, each with where it is drawn and, for a link, its two drawn ends. A view
  repainting six thousand objects cannot ask per object.
* `objects_in` (the rubber band) takes a node or subnet whose position is inside the rectangle and
  a link only when **both** ends are — the rule that makes a band select a sub-network rather than
  every wire that happens to cross it. The rectangle is normalised, so a band drawn up and to the
  left is the same band.
* Every walk up a parent chain is bounded by the subnet count: a cycle is a model the loader
  refuses, but an editor can hold one between two commands and the canvas repaints in between.
* `scope_chain_of` is that walk, once and indexed: the steps from the top level down to a scope,
  plus whether the chain reaches the top at all (a parent that names no subnet, or a cycle). It is
  here rather than in a view because bounded is not the same as affordable - the version in the
  widget looked each step up with a linear search and noticed a repeat by searching the steps so
  far, which is quadratic in the nesting twice over and was paid on every edit
  (`sim/docs/ui-canvas.md` 3.9 and 8.2).
* **Each query indexes the model once.** Resolving both ends of every link is nodes x links if
  each end is searched for linearly, and that was measured at 35 ms for one `hit_test` on 2000
  nodes and 4000 links. `hit_test_all`, `objects_of_scope` and `objects_in` build a `ScopeIndex`
  first: every node and subnet by name, and every subnet's representative in the scope worked out
  once for all the links that end in it. The index is per call and never cached on the model -
  nothing here owns the model, and a stale index would be worse than a rebuilt one. Numbers in
  section 9.

## 5. The palette

`Palette::from_document(model)` plus `add_library(path)` (through `model::io::load_file`, so a
library is validated exactly as a document — the palette cannot offer a model out of a file the
simulator would refuse to read) or `add_library(model, source)` for one already in memory.

An entry carries what a palette shows: the kind, the name, the description, the source (empty for
the document), and for a link model its `LinkKind`, because a palette groups bus links away from
point-to-point ones — they are not interchangeable.

**The name-clash rule is FIRST WINS, with the document first of all.**

1. The document's own models beat every library's, because the document is what will be saved and
   run: preferring a library's definition would place a node that behaves differently from the one
   already on the canvas under the same name.
2. Among libraries, the one added first wins, which makes the user's open order the order of
   precedence and the result independent of the file system.
3. **The loser is not dropped.** It stays in the list with `shadowed` set and its source named, so
   the palette can say that two libraries offer `station` and which one a placement will use.
   Hiding it silently is how a user ends up believing they placed something they did not.
   `entries()` is ordered by (kind, name, source order), so a shadowed entry sits directly after
   the entry that shadows it; `visible()` is what can be placed.

Each source model is held **separately**, not in one growing vector of them: `source_model()`
hands out a `const model::Model*`, a view keeps it while the user looks at an entry, and a library
opened in the meantime must not move the model that pointer names. (`find()`'s `PaletteEntry*` is
the other way round and says so: the next `add_library` re-sorts the list and invalidates it.)

**Placing is an import.** A node placed from a library needs its definition in the document, or
the document holds a node whose node model is not there. `collect_node_model(library, name)`
gathers the node model, the process models its modules run, and the packet formats those name —
transitively, because a packet format can carry another. `ImportNodeModel` appends what the
document lacks and refuses with `InUse` when the document already has one of those names with
*different* content, naming it in `conflict()`: taking the document's definition would place a
node that looks like the library's and behaves like the document's, and overwriting it would
change every node already placed. An identical definition is simply not appended again.

## 6. The run driver

A run is **a separate process, not a thread.** A simulation that crashes, exhausts memory or gets
stuck in a model's own loop must not take the user's unsaved document with it. The cost is that
progress travels over a pipe instead of a variable.

`RunRequest` is the options of `netlab run`, and `command_line()` turns them into the argument
vector — which a view can show the user and a test can check without starting anything. The
duration travels in **picoseconds** (`<N>ps`, which the CLI's `parse_duration` accepts), so
nothing is rounded between what the editor shows and what the run does.

`RunProcess` is `posix_spawn`, one pipe carrying the child's standard output and standard error in
the order it wrote them, and a non-blocking read:

* `start()` returns a sentence for the user on failure, because there is nothing a caller can do
  with an `errno` but say it.
* `poll()` never blocks: it drains the pipe, parses the progress lines, reaps the child if it has
  ended, and returns whether the run is still going — so a view drives it from a timer and the
  editor's event loop is not involved. `wait(timeout_ms)` is the same loop for a test or for a
  close-the-window path.
* `cancel(grace_ms)` sends SIGTERM so the child can close what it has written, and SIGKILL if it
  is still there `grace_ms` later (the escalation happens inside `poll`). A `grace_ms` of 0 sends
  SIGKILL alone: sending both at once leaves which signal ends the child to a race, which is how
  the test for it first failed. **A run that ends after a cancel reports `Cancelled` whatever its
  exit status**, because a simulation killed mid-write may exit any way it likes and the user
  asked for it to stop.
* The destructor kills and reaps a child that is still running: a destructor must not leave a
  simulation writing into a results directory nobody is watching.
* `parse_progress_line` takes the simulated time, the per-cent and the event count out of
  `netlab: t=0.5s 50.0% events=12345`, and requires **all three** before it believes a line is a
  progress line — the same stream carries warnings, and a warning that ends a word with a per-cent
  sign must not move the progress bar. `RunProgress::known` is false until the first one arrives,
  which matters: a bar sitting at zero because nothing has been reported yet should not look like
  a run stuck at zero per cent. A value that is not finite is **not** a progress line either:
  `from_chars` accepts `nan` and `inf`, every range check on a NaN is false, and a NaN that
  reached a progress bar as a width would be undefined behaviour in the widget.
* The transcript is **capped** at `kMaxRunOutputBytes` (4 MiB). What comes down that pipe is not
  under this program's control - a model with a print in a packet handler writes a line per event -
  so past the cap the middle is dropped with a line saying so, keeping the beginning (what the run
  is) and the end (what went wrong). `output_elided()` is how many bytes went, and is 0 for every
  run that says less than the cap.

There is one clock in this library, `std::chrono::steady_clock`, and it measures how long to wait
between asking a stopping child whether it has stopped. The determinism rule in `sim/CONTRACT.md`
is about what a run produces; this is about when a window repaints.

## 7. Tests

`netlab_ui_core_tests`, one ctest suite, **292 test cases / 8666 assertions** at this revision,
measured in the development build (Debug, ASan+UBSan, GCC 15.2.0) of 2026-12-17; 31 of those cases
are the creation commands' (`tests/test_definition_commands.cpp`), and the suite stood at 261 cases
before them. It was 131 cases / 6822 assertions when this document was first written - the canvas
and its two reviews added six commands and queries between them: the
scope-aware geometry, `MoveSubnet` and `NothingToDo` from the editor itself, the subnet's hit
shape from its fidelity review, and `DeleteObjects` and `scope_chain_of` from its cost review -
the two reviews of 2026-12-11 added 32 cases between them, the correctness review 13
and the robustness review 19 (`tests/test_hostile.cpp`, `tests/test_lifetime.cpp` and
`tests/test_scale.cpp`; section 9 says what they hold). `tests/sample.hpp` holds the
model they edit: lists in an order that is not the order their references are in, two subnets one
inside the other, a node model with four modules wired in both directions, a packet format that
carries another, a link that names the modules at its ends, and two scenarios. A test on a model
where every list has one entry passes with an undo that appends, which is why this one does not.

Four things the tests check beyond apply/revert/compare-equal:

* **The claims about the loader are checked against the loader.** The first case runs
  `model::validate` on the sample, and several cases validate (and write, and re-load) the model
  after an edit — so "this is the format's rule" is not a comment but an assertion.
* **A creation command is checked against the loader in BOTH directions.** Every definition
  `tests/test_definition_commands.cpp` expects to be refused is also pushed into the document by
  hand and run through `model::validate`, which must refuse it too; every definition expected to be
  accepted is one the validator passes afterwards, and one of them is written to a file and loaded
  back and required to compare equal. That is what "refusing exactly what the loader refuses, no
  more and no less" means as a test rather than as a claim — including a case for a definition that
  exercises every corner of the type system at once (an enum with a default, a derived attribute, a
  ranged double with units, extensions, and a full state table) which the editor must NOT refuse.
* **The FSM seam is checked against the engine**, by compiling a round-tripped machine and running
  it (section 3).
* **The awkward edits are checked, in `tests/test_review_fidelity.cpp`**: a delete whose object
  is referred to from a scenario, a rename onto a name the document already uses somewhere else,
  an edit that makes the document invalid and the undo that has to get back out of it, a redo
  that cannot apply, and a state machine whose state and executive names are not C++ identifiers.
  Each of those cases failed before the change that sits next to it.
* **The run driver is checked against the real simulator**, not a mock: a run that finishes with
  progress and a results directory, a run that fails with the message the simulator printed and
  its exit code 3, a cancellation, a kill, a second run through the same driver (which must not
  inherit the first one's transcript or leak its pipe), and a destructor that leaves nothing to
  reap. The test links the `netlab` target through `add_dependencies` and gets its path from
  `NETLAB_UI_SIM_EXE`; the library itself knows nothing about the CLI beyond the shape of its
  command line.

## 8. What this layer does NOT do

Honestly, and in the order someone will miss them:

1. **No `DeleteSubnet`.** `AddSubnet` and `Reparent` are there; deleting a subnet has to decide
   what happens to what is inside it (delete it all, or move it up a level), and that is a product
   decision rather than a mechanical one. A user can empty a subnet with `Reparent` and is then
   left with an empty subnet they cannot remove, which is the gap.
2. ~~**No `MoveModule`.**~~ **Fixed, 2026-12-17**, by the change that stores the diagrams'
   geometry in the model (`sim/docs/model-authoring.md` 4a): `model::Module` carries `x`, `y` and
   `has_position`, the format change it needed is `kFormatMinor` 1, and `MoveModule`, `MoveState`
   and `ArrangeFsm` are in the catalogue above. An unplaced module is still laid out by
   `layout_of_node_model`, which is what `has_position` being per module is for. (Noticed while
   merging the creation commands into this document, which is why the item is struck here rather
   than rewritten where it was written.)
3. ~~**Nothing generates code.**~~ **Superseded, 2026-12-17.** This layer still generates nothing
   itself — the generator and the compiler are `netlab_process` (`generate.hpp`, `compile.hpp`) —
   but it now carries the whole of the editor's side of authoring: the three commands that put an
   author's code into the model (2.2), the buffer, lexer and commit rule a code window is built
   on (2.1.2), and the mapping from a compiler's output back to the block the author wrote
   (2.1.3). A machine drawn here **is** runnable without anyone writing C++ by hand, provided a
   compiler exists on the machine. `sim/docs/model-authoring.md` is the design and the record of
   what each phase measured. What this layer still does not assume is that an executive NAME is
   an identifier: the names are text, as they were.
4. **No editing of attribute DEFINITIONS** (`AttrDef`) on node models, link models or process
   models — only of attribute *values* on instances and modules, and of the process model's own
   attribute list through the state table. An interface editor for the type system is its own
   piece of work.
5. **No link-model editor commands.** `LinkModel` is a small record (rate, delay, error model)
   and its editor is a form; `ImportLinkModel` puts one in the document, but there is no
   `SetLinkRate`. A form over a few scalars is the next hour's work, not a risk.
6. **No `SetLinkEndpoints`.** The specification lists it. Re-attaching an existing link to another
   node is a delete and an add today.
7. **The run driver does not read results.** It starts a run and reports how it ended; the results
   browser reads `results::reader` and must use `results::aggregate` for means and intervals
   rather than growing its own. Nothing of that is here.
8. **The palette does not watch the file system.** A library loaded from a file is a snapshot; if
   the file changes, nothing notices.
9. **No statistic discovery.** The specification asks the scenario editor to offer the statistics
   the model's modules actually register. That list comes from the engine's registry (what
   `netlab info` prints), and this layer does not read it yet: `SetStatSelection` takes whatever
   name it is given.
10. **No clipboard, no grouping, no alignment, no multi-object move.** `MoveNode` moves one node,
    and `run_coalescing` makes a drag of ONE node one undo entry (section 2); a drag of a
    multi-object selection is still one command per object per event, and wants a command that
    moves a set.
11. ~~**`position_of` for a link is scope-free.**~~ **Fixed** by the project canvas
    (`sim/docs/ui-canvas.md` 3.3): `position_of` now takes the scope, a link's position is the
    midpoint of the two objects it is *drawn between*, and an object that is not drawn in the
    scope asked about has no position in it. The old signature is gone rather than deprecated, so
    no later editor can call the wrong one, and `layout_of_scope` is the batched form of the same
    answer. `tests/test_selection.cpp` holds the case that used to be wrong.
12. **Qt absence is argued, not measured here.** Qt 6.10.2 *is* installed on the project server,
    so "builds with Qt absent" was verified the only way it can be on this machine: `ui::core`
    includes nothing from Qt, and with the default `-DNETLAB_BUILD_UI=OFF` the configure never
    calls `find_package(Qt6)` (the call is inside the option's `if` in `sim/ui/CMakeLists.txt`).
13. **Nothing refuses a command that changes nothing - except the two moves.** The decision this
    review left to the app layer was taken by the project canvas, which is the editor that pays
    for it: `EditError::NothingToDo` exists, and `MoveNode` and `MoveSubnet` return it when the
    object is already where the command asks. An error value rather than a successful no-op,
    because `Ok` costs an undo entry, a discarded redo branch, a modified flag and a
    revalidation; a view treats it as success with nothing to say.
    **Still open**: a `SetAttr` to the value it already has, and a `ReorderField` /
    `ReorderTransition` with `from == to`, both still return `Ok`. They belong to editors that do
    not exist yet, and their authors now have the value to return. See `sim/docs/ui-canvas.md`
    3.4.
14. **The document's validity says nothing about the state machines.** `Document::validity()` is
    `model::validate`, and to the model format a `state_table` is an opaque `Value` tree. So a
    machine with a forced loop, a state with no outgoing transition, or a table this build cannot
    decode at all is a document the status area calls **valid**, while every `FsmCommand` on it
    returns `ValueInvalid` and the engine refuses it at run time. `decode_fsm` gives a path and a
    message, so a process editor can report it per process model; nothing makes the document do
    so, and the engine's structural rules (`FsmEngine::compile`) cannot be reused here because
    compiling needs a `Binder` full of bound C++ functions that an editor does not have.

15. **`ImportLinkModel` does not tell identical from different.** `ImportNodeModel` does: it
    answers `NameInUse` when the document already holds exactly the definition being imported, and
    `InUse` with `conflict()` naming what differs. `ImportLinkModel` answers `NameInUse` for any
    name it finds, whatever that name holds, so importing a link model into a document that has a
    *different* one of that name looks to the caller like "already there" and quietly leaves the
    document's own definition in place. Found by the project canvas, which imports on placement
    (`sim/docs/ui-canvas.md` 9, item 17).

16. **An FSM edit on a process model whose state table is empty still writes `model: ""`.**
    `AddProcessModel` writes the name into the table it creates, so a process model created through
    this layer is right from the start and `RenameProcessModel` keeps it right. A process model
    that arrives some other way with the default empty compound — `ImportNodeModel` from a library,
    a hand-written file, a document from before this change — gets `model: ""` from its first
    `AddState`, because `FsmCommand::apply` encodes exactly the `FsmDef` it decoded. The fix is one
    line in `FsmCommand::apply` (fill `def.model` from the process model's own name when it is
    empty) and it is deliberately NOT in this change: it rewrites the state table of every such
    model on the next edit, which is a decision for the process editor's own wave and wants its own
    test. What makes it worth writing down is what it costs — `process::load_model` registers an
    authored model under `FsmDef::model`, so a machine authored on top of an imported model would
    register under the empty string and no module would find it.

17. **No creation command for link models, scenarios or subnets.** 3.5 asked for the three kinds
    that have editors. A scenario is edited by `scenario_commands.hpp` and created by nothing; a
    link model has `ImportLinkModel` and no `AddLinkModel`; and item 1 above is the subnet half of
    the same gap. None of them is harder than what is here — they were left out to keep one change
    to one subject.

## 9. Cost, hostile input and lifetime

Written by the robustness review of this layer (2026-12-11). Everything in this section was
measured rather than reasoned about, on the project server (32 cores shared with other agents),
and the numbers come in pairs because the two builds differ by about thirty times: the ordinary
development build is unoptimised with ASan and UBSan on, and an interface is shipped optimised.

### 9.1 What an ordinary project costs

A project of **2000 nodes and 4000 links** in one scope, every link naming the module at each of
its ends - ordinary for a campus model - written to a `.nlm` and opened again. The two columns
were measured back to back with the same `tests/test_scale.cpp`, the second with this branch's
sources and the first with the sources it started from: `-O2`, sanitizers off, machine load
average 20 (this server is shared, which is why the pair matters more than either number).

| operation | before | after |
|---|---|---|
| `Document::open` (load + validate) | 2.3 ms | 2.3 ms |
| `model::validate` alone (every edit pays this) | 0.7 ms | 0.7 ms |
| `hit_test` at the top level | **35.5 ms** | **1.7 ms** |
| `objects_of_scope` (6000 objects) | 19.1 ms | 1.5 ms |
| `objects_in`, the whole sheet | 35.4 ms | 2.2 ms |
| `Selection::prune` of 6000 refs | 27.1 ms | 0.7 ms |
| one `MoveNode` through `Document` with the sheet selected | **29.0 ms** | **1.4 ms** |
| `RenameModule` with every link naming its ports (and its undo) | 17.8 ms | 0.9 ms |
| `Palette::from_document` of a 4000-model library | 22.6 ms | 1.1 ms |

Those were nodes x links, selection x nodes, or palette x palette; `ScopeIndex` and the
by-name index in `edit_detail.hpp` make them one pass plus a binary search. The `MoveNode` number
matters most: a drag emits a move per mouse event and the document prunes after every one, so
29 ms was a drag that could not keep up with a pointer. What is left of it is mostly the
continuous `model::validate`, which is the deliberate cost of telling a user about an invalid
document now rather than at save time.

`tests/test_scale.cpp` keeps both a printed measurement (tagged `[scale]`) and a **regression
test that is not a benchmark**: it times `hit_test` and `prune` at 1000/2000 and again at
2000/4000, alternating between the two sizes and taking the minimum of three rounds, and requires
the larger to cost less than three times the smaller. Doubling the project doubles the work
(measured 2.0-2.1 across runs); before the index it was 3.6 and 4.1, which is the shape of a
square. The ratio is the assertion rather than a millisecond figure because this server is shared:
a threshold in milliseconds would fail on a busy afternoon and pass at night, and a test that
fails for a reason that is not in the code gets switched off.

The measurements cost the suite 11 of its 30 seconds with the sanitizers on (19 s without them,
2 s at `-O2`), which is why they are tagged: `netlab_ui_core_tests ~[scale]` is the suite without
them, and the regression test above is deliberately NOT tagged, so an ordinary run still catches a
return to nodes x links.

What was measured and left alone: `visible()` copies the list (52 us for 8000 entries), and
`hit_test` still rebuilds its index per call. A canvas that hit-tests on every mouse-move at 60 Hz
would spend about a tenth of a core doing it; one that hit-tests on a click would not notice. If hover
highlighting ever needs it, the next step is a `ScopeIndex` the canvas keeps and a way to know the
model has changed - which is a decision for the canvas, not for this layer.

### 9.2 Memory over a long session

A thousand node additions through the document cost **0.7 MB** of resident memory optimised - the
undo stack itself is a few hundred bytes a command, and the model's own growth is most of that.
(Resident memory in the sanitized build is not comparable: ASan's allocator keeps freed blocks in
quarantine, and the same thousand edits read as 440 MB there.) The exception
is the process editor: an FSM command keeps the whole previous `state_table`, which on a 200-state
machine is **334 KiB per edit** (measured as resident memory; `footprint()`'s estimate from string
capacities is 592 KiB, deliberately on the high side). A thousand edits is 334 MB that nothing
ever released. That is what `history_budget()` is for (section 2), and
`tests/test_lifetime.cpp` drives 2000 FSM edits under an 8 MiB budget: the history stays inside
it, the recent edits still undo, and a document whose save point has been forgotten keeps
reporting itself modified rather than claiming to be clean.

### 9.3 A document that is not well formed

`tests/test_hostile.cpp`. A `.nlm` can come from an older build, another tool, or a bad disk, and
a document can be malformed *while it is being edited* - a link drawn before its second node, a
subnet reparented in two steps. Checked, under ASan and UBSan:

* A file that is missing, empty, 4 KiB of noise, truncated, or a directory: refused, or opened
  into a document whose own verdict matches `model::validate`'s and which still takes edits.
  (The last bytes of a `.nlm` are alignment padding the loader never reads, so a file cut one or
  two bytes short legitimately still loads - that rule is the loader's and its tests own it.)
* A model with a node in a subnet that is not there, a link to a node that is not there, a subnet
  that is its own parent, and two subnets that are each other's parent: every geometry function
  answers in every scope, every command still edits what is reachable, `Reparent` still refuses to
  deepen a cycle, and undoing everything returns the model byte for byte.
* Names a text field can produce: exactly 256 bytes is accepted and survives a round trip through
  the file; 257 is refused by every command that takes a name; a newline, a tab, a `\x7f` and a
  NUL are refused; so is an empty name.
* A state table that is a scalar, a list, a compound with the wrong kinds in it, or 64 compounds
  deep: refused with a path, and the model untouched.
* A progress line of `nan%`, `inf%`, `-40%`, `500%` or `t=nans`: either not a progress line, or a
  `fraction` that is finite and between 0 and 1.
* **A format graph that shares its sub-formats.** 61 packet formats, each carrying the next twice:
  no cycle, and `model::validate` accepts it. Walking it as a tree is 2^60 paths: measured at
  2.5 ms for 16 formats, 12 ms for 18 and 59 ms for 20, so every two more headers multiplied the
  time by about five, and 60 of them did not finish in ten minutes.
  `format_width` and the cycle check behind `AddField` now visit each format once and are
  iterative, so the test (depth 60) returns the exact answer, 2^60 bits, instead of never
  returning. The addition saturates rather than wrapping, because such a graph can describe a
  width no integer holds.

### 9.4 Ownership

* `Palette::source_model()`'s pointer survives later libraries (9.1's table note; the test for it
  was a heap-use-after-free under ASan before the sources were held one by one).
* **An editor must not keep a pointer or a reference into the model across a command.** Commands
  erase from and insert into `Model`'s vectors, so a `const model::Node*` taken before an edit can
  name a different node after it, or nothing. `ObjectRef` is `(kind, name)` for this reason: it is
  the only identity in this layer that survives an edit. The same applies to `Document::model()`
  itself across a `Document` being moved or replaced (opening another file), which is why the app
  layer holds the document and asks it for the model rather than caching the reference.
* Nothing in this layer starts a thread, so there is nothing here for TSAN to find; the one
  concurrency it has is a child process, and `tests/test_lifetime.cpp` checks that ten runs
  dropped without being polled - including ten cancelled with a minute of grace nobody waits for -
  leave no open descriptor and nothing for `waitpid(-1)` to reap.
