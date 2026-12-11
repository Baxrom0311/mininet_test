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

**A rename undoes the references it wrote, not the ones that match its new name.** `RenameNode`
records the position of every reference it rewrote - link end, override, statistic scope - and
the undo rewrites exactly those. Matching by name a second time is a different operation: a
document may legitimately already hold a reference that says the new name (a statistic scope
need not name a node at all, and an override naming a node that is not there is a state an
editor passes through), and a name-matching undo captured it too and pointed it at the old
object. That is silent data loss in the one place it matters most, because an override carries
the value a scenario runs with.

### 2.2 The catalogue

Project editor (`commands.hpp`, written in the first commit of this layer):

| command | what it touches | note |
|---|---|---|
| `AddNode`, `DeleteNode`, `MoveNode`, `RenameNode` | `Model::nodes` | `DeleteNode` takes the links that end on the node, and the scenario overrides that name the node or any of those links, and restores all of them at their positions; `MoveNode::merge` can collapse a drag into one undo entry, but the document does not call it (see section 8); `RenameNode` follows into links, overrides and statistic scopes |
| `AddLink`, `DeleteLink` | `Model::links` | `DeleteLink` takes the scenario overrides that name the link |
| `AddSubnet`, `Reparent` | `Model::subnets`, the `subnet`/`parent` of what moves | `Reparent` walks the parent chain, so a subnet cannot be moved below itself |
| `SetAttr`, `ClearAttr` | the `attrs` of a node or a link | |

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

Process editor (`fsm_commands.hpp`): `AddState`, `DeleteState`, `RenameState`, `SetStateForced`,
`SetInitialState`, `AddTransition`, `DeleteTransition`, `SetTransitionCondition`,
`SetTransitionExecutive`, `ReorderTransition`.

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
| `fsm_version` | Int | `kFsmEncodingVersion` = 1 |
| `model` | String | `FsmDef::model` |
| `initial` | String | `FsmDef::initial` (empty = the first state) |
| `doc` | String | `FsmDef::doc` |
| `subqueue_count` | Int | `FsmDef::subqueue_count` |
| `states` | List of compound | `{name, forced, enter_exec, exit_exec, doc}` |
| `transitions` | List of compound | `{from, to, condition, executive, name}` |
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
and `y`, so a position is a model fact and there is nothing for a view to own.

`ObjectRef` is `(kind, name)` — unique per kind in a `.nlm`, so it is a stable identity that
survives an edit to another part of a list, which a pointer or an index would not. `Selection` is
a sorted set of them with `add` / `remove` / `toggle` / `clear` / `contains`, plus `single()`
(the question a property sheet asks) and `prune(model)`. `Document` holds one, prunes it after
every command, undo and redo, and does not put selection changes on the undo stack: undoing a
click is not something a user asks for.

**The hit radii, and why they differ.** `HitParams` holds them in model units, and a view that is
zoomed passes them divided by its scale, so the target stays the same size in pixels.

* `node_radius` **12** — a node icon is about 24 units across, so this is the icon itself. A click
  inside the icon is a click on the node and needs no tolerance added to it.
* `link_tolerance` **4** — a link is a line one or two units wide, far too thin to hit, so it
  needs real slack. It is deliberately *smaller* than the node radius: every link ends at a node,
  so a tolerance as wide as the icon would let the wire steal the clicks meant for the node, and
  the node is what a user clicks a hundred times more often.
* `subnet_radius` **16** — a subnet is drawn larger than a node because it stands for a whole
  network inside it.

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
* `objects_in` (the rubber band) takes a node or subnet whose position is inside the rectangle and
  a link only when **both** ends are — the rule that makes a band select a sub-network rather than
  every wire that happens to cross it. The rectangle is normalised, so a band drawn up and to the
  left is the same band.
* Every walk up a parent chain is bounded by the subnet count: a cycle is a model the loader
  refuses, but an editor can hold one between two commands and the canvas repaints in between.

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
  a run stuck at zero per cent.

There is one clock in this library, `std::chrono::steady_clock`, and it measures how long to wait
between asking a stopping child whether it has stopped. The determinism rule in `sim/CONTRACT.md`
is about what a run produces; this is about when a window repaints.

## 7. Tests

`netlab_ui_core_tests`, one ctest suite, **105 test cases / 1019 assertions** at this revision
(2.4 s wall under GCC 15 with ASan and UBSan on an idle machine; 2.8 s under Clang 21). `tests/sample.hpp` holds the
model they edit: lists in an order that is not the order their references are in, two subnets one
inside the other, a node model with four modules wired in both directions, a packet format that
carries another, a link that names the modules at its ends, and two scenarios. A test on a model
where every list has one entry passes with an undo that appends, which is why this one does not.

Three things the tests check beyond apply/revert/compare-equal:

* **The claims about the loader are checked against the loader.** The first case runs
  `model::validate` on the sample, and several cases validate (and write, and re-load) the model
  after an edit — so "this is the format's rule" is not a comment but an assertion.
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
2. **No `MoveModule`.** The specification's table lists it. A module's position in the node
   editor's block diagram has nowhere to live: `model::Module` carries no coordinates, and adding
   them is a format change. Until then the node editor must lay its blocks out itself.
3. **Nothing generates code.** `fsm_commands` edits the graph; a condition or an executive is a
   name bound to a C++ function at build time, so a machine drawn here is not runnable until
   someone writes those functions. The specification's section 4.3 describes the eventual path
   (code blocks in `ProcessModel::extensions`, a generated translation unit) and explicitly
   defers it. What this layer does is avoid closing that door: the names are text and nothing
   assumes they are identifiers.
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
10. **No clipboard, no grouping, no alignment, no multi-object move.** `MoveNode` moves one node;
    a drag of a selection is several commands today and should become one. `MoveNode::merge`
    exists but **the document never calls it**, and a caller cannot either: `Document::run` takes
    ownership of the command, so there is nothing left to merge into, and `merge` changes the
    command's target position without applying it. Collapsing a drag needs either a
    `Document::run_merging(...)` or an app-side "hold the gesture, issue one command at the end".
13. **Nothing refuses a command that changes nothing.** A `MoveNode` to the position the node
    already holds, a `SetAttr` to the value it already has, a `ReorderField`/`ReorderTransition`
    with `from == to`: each returns `Ok`, joins the undo stack and marks the document modified.
    A canvas produces the first of those on every plain click of a node, so the document will
    claim unsaved changes and offer an undo that does nothing. Fixing it properly means either an
    `EditError` value for "nothing to do" (which every exhaustive `switch` on `EditError` in the
    app layer would then have to handle) or a `Command` hook that says whether an apply changed
    anything; both are decisions for whoever owns the app layer, so this review left them alone.
14. **The document's validity says nothing about the state machines.** `Document::validity()` is
    `model::validate`, and to the model format a `state_table` is an opaque `Value` tree. So a
    machine with a forced loop, a state with no outgoing transition, or a table this build cannot
    decode at all is a document the status area calls **valid**, while every `FsmCommand` on it
    returns `ValueInvalid` and the engine refuses it at run time. `decode_fsm` gives a path and a
    message, so a process editor can report it per process model; nothing makes the document do
    so, and the engine's structural rules (`FsmEngine::compile`) cannot be reused here because
    compiling needs a `Binder` full of bound C++ functions that an editor does not have.
11. **`position_of` for a link is scope-free**, reporting the midpoint between its two *nodes*
    rather than between the objects it is drawn between in the current scope. The hit test uses
    the scope-aware endpoints; a label placed with `position_of` in a scope where one end is a
    subnet icon would be in the wrong place.
12. **Qt absence is argued, not measured here.** Qt 6.10.2 *is* installed on the project server,
    so "builds with Qt absent" was verified the only way it can be on this machine: `ui::core`
    includes nothing from Qt, and with the default `-DNETLAB_BUILD_UI=OFF` the configure never
    calls `find_package(Qt6)` (the call is inside the option's `if` in `sim/ui/CMakeLists.txt`).
