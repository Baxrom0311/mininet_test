# Specification: the desktop interface

Status: specification, 2026-12-11. Nothing in this document is built yet. It is written against
the data structures that already exist in this tree, and every structure it names is one a reader
can open today: `sim/modules/model/include/netlab/model/model.hpp`,
`sim/modules/process/include/netlab/process/fsm.hpp`,
`sim/modules/results/include/netlab/results/reader.hpp`.

## 1. What this is, and the one thing it must not become

The simulator is complete enough that the thing holding it back is no longer the engine: it is
that building a network means writing C++. A modelling environment is the product. This document
specifies it.

The rule from `sim/CONTRACT.md` applies here more sharply than anywhere else in the tree, because
a user interface is the part of a product that is most visibly *shaped* like its ancestor. We
study the reference product to learn **what jobs it does** - which editors exist, what each one
is responsible for, what a user is able to express - and we implement those jobs independently.
No screenshot is traced, no dialog is reproduced, no icon is copied, no menu text is transcribed.
The study notes and screenshots stay outside the repository, in `~/netlab-oracles/opnet-study/`,
and nothing from them lands here but facts about what a network modelling tool has to be able to
do. A reviewer of this work should check it against that rule first and against the widget code
second.

## 2. Layers

Three layers, and the dependency arrows all point one way:

```
  sim/ui/app     Qt 6 Widgets. Views, dialogs, canvas items, menus. No model rules live here.
      |
      v
  sim/ui/core    Qt-free C++23. The document, the command stack, selection, validation,
      |          the palette, the run driver. Catch2 tests. Builds and is tested with no Qt
      |          installed at all, which is why it is where the rules live.
      v
  model / process / netmodel / results / validate      the existing modules, unchanged
```

`sim/ui/core` having no Qt dependency is not tidiness. It means every rule the interface enforces
is testable in the same test suite as the rest of the tree, under the same sanitizers, in a
headless run - and that a defect in "what an edit does" can never hide behind "the widget did it".

## 3. The document

The document is `model::Model`, which already carries exactly what a project holds:
`node_models`, `process_models`, `link_models`, `packet_formats`, subnets, nodes, links and
scenarios. `model::io` already loads and writes it as `.nlm`. The interface adds no second
representation of a network and no parallel in-memory format: the thing on screen IS the thing
that is saved, and the thing that is saved is the thing the simulator runs.

`ui::core::Document` wraps it with the four things an editor needs and a data structure does not
have: the path it came from, whether it is modified, an undo stack, and a current selection.

### 3.1 Edits are commands, and every command is invertible

Every change goes through a command object with `apply(Model&)` and `revert(Model&)`. Nothing in
the app layer mutates a `Model` directly - that is enforced by the app layer only ever holding a
`const Model&` and a command sink.

The reason is not undo. It is that an invertible command is a testable one: a test can apply a
command to a model, revert it, and require the model to compare equal to what it started as -
and every structure in `model.hpp` has `operator==` defaulted, so that test is one line. The
first-wave command set:

| command | touches |
|---|---|
| `AddNode`, `DeleteNode`, `MoveNode`, `RenameNode` | `Model::nodes` |
| `AddLink`, `DeleteLink`, `SetLinkEndpoints` | `Model::links` |
| `AddSubnet`, `DeleteSubnet`, `MoveIntoSubnet` | `Model::subnets`, and the `subnet` field of what moves |
| `SetAttr`, `ClearAttr` | the `attrs` of a node, link or module (a `NamedValue` list) |
| `AddModule`, `DeleteModule`, `MoveModule` | `NodeModel::modules` |
| `Connect`, `Disconnect` | `NodeModel::connections`, stream and statistic wire alike |
| `AddState`, `DeleteState`, `SetInitialState`, `SetStateKind` | `FsmDef::states` |
| `AddTransition`, `DeleteTransition`, `ReorderTransitions` | `FsmDef::transitions` |
| `AddField`, `DeleteField`, `SetFieldWidth` | `PacketFormat::fields` |
| `SetScenarioSeed`, `SetScenarioDuration`, `AddOverride`, `SetStatSelection` | `Scenario` |

`DeleteNode` is the one to be careful with and the one the tests should be hardest on: deleting a
node deletes the links that end on it, and reverting must bring both back, in their original
order, with their attributes. Order matters because `.nlm` is written canonically and two models
that differ only in list order are not equal.

### 3.2 Validation is continuous, not a button

`model::io` already validates on load. The interface runs the same validation after every
command and shows what it says, because the alternative - letting a user build an invalid model
for an hour and telling them at save time - is the failure mode that makes a modelling tool
unpleasant. A command that would make the model invalid is still applied; it is the model that is
marked invalid, with the offending object highlighted. Refusing edits mid-construction would make
it impossible to, for example, add a link before adding the node it will end on.

## 4. The editors

Each editor is a view onto one part of the document. They are the jobs a network modelling tool
has to do; the mapping to our own structures is what makes each one concrete.

### 4.1 Project editor

The canvas. Subnets, nodes and links, placed in two dimensions, with a background the user
chooses (none, a grid, a geographic map, or an image). Edits: place from the palette, select,
move, connect, delete, descend into a subnet and come back up. `Subnet`, `Node`, `Link` carry `x`
and `y` already, so position is a model fact and not view state.

A subnet is a container with a parent, so the canvas is a tree of scopes and the editor shows one
scope at a time. The breadcrumb is the `parent` chain.

Rendering is `QGraphicsView` with one item per object. The thing to get right is that selection
and hit-testing live in `ui::core` as geometry over the model, not in the scene graph, so that a
headless test can select a node by clicking a coordinate.

### 4.2 Node editor

A node model is modules and the connections between them - `NodeModel::modules`,
`NodeModel::connections`. The editor is a block diagram: modules as blocks placed in a column
layout by role (receivers at the bottom, transmitters at the top is a convention, not a rule),
stream connections as solid lines, statistic wires as a second, visually distinct kind.

`Connection` carries `src_index` and `dst_index`, which are stream indices: the editor must show
them, because getting a stream index wrong is the single most common way to build a node model
that compiles and does nothing.

### 4.3 Process editor

`FsmDef` is a state machine as data: states that are forced or unforced, transitions in
declaration order, each with a condition name and an executive name. The editor is a graph:
states as circles, forced ones drawn differently from unforced ones, transitions as arrows
labelled with their condition.

**Declaration order is evaluation order.** The editor must make that order visible and editable -
a numbered list beside the graph, reorderable - because two transitions out of one state whose
conditions can both be true will fire the first, and a user who cannot see the order cannot see
the bug.

**The open design question, stated rather than hidden.** Today a condition and an executive are
*names bound to C++ functions* at build time. A graph editor alone therefore cannot produce a
runnable process model: the user draws the machine and then writes C++ somewhere else. The
reference product solves this by holding the code in the model and generating a compilable
source file from it. The specification's position is to do the same:

- the editor holds a code block per executive, per condition, and per state body, as text in the
  model (`ProcessModel::extensions`, which is a `NamedValue` list and can hold them without a
  format change);
- "compile" generates one C++ translation unit per process model and builds it into a shared
  library the simulator loads;
- the generated file is a build artefact and is never committed.

That is a wave of work on its own and is NOT part of the first wave. Until it exists, the process
editor edits the graph, and the code blocks are read-only text showing which C++ symbol each name
binds to. The first wave must not paint itself into a corner that makes the code path
impossible - specifically, it must not assume an executive name is a valid C++ identifier chosen
by a programmer, because once the user types them they will not be.

### 4.4 Link model and packet format editors

`LinkModel` is a small record - rate, delay, error model, attributes - and its editor is a form.
`PacketFormat` is a field list with widths, and its editor is a field table with a width ruler
drawn from the sum of `PacketField::bits`. The ruler is the point of it: a user who can see that
their header is 37 bits will not ship a header that is 37 bits.

### 4.5 Scenario and statistics

`Scenario` holds the seed, the duration, the attribute overrides and the statistic selection.
Overrides are what make a scenario a scenario rather than a second copy of the network, so the
editor presents them as a table against the objects they target, and shows the effective value
beside the model's own.

Statistic selection (`StatSelection`) is how a run is told what to record. The interface presents
the statistics the model's modules actually register - which it can know, because the modules
register them by name - rather than a free-text field.

### 4.6 Running, and results

A run is the existing engine, in a separate process, writing the existing binary results format.
The interface starts it, shows progress, and reads the results back through
`results::reader` and its memory mapping. A separate process, not a thread, for one reason worth
stating: a simulation that crashes or runs out of memory must not take the user's unsaved work
with it.

The results browser draws the series that a run produced. The project already has the statistics
machinery - means, confidence intervals, the aggregation in `results::aggregate` - so the browser
is a view onto it and must not grow its own second implementation of a mean.

## 5. What the first wave is

In order, each buildable and testable on its own:

1. `ui::core`: `Document`, the command stack, the command set of section 3.1, selection and
   hit-testing geometry, continuous validation. No Qt. Catch2 tests, including the
   apply-revert-compare-equal test over every command.
2. The project editor: canvas, palette, placement, connection, subnet descent, attribute
   inspector.
3. The node editor and the packet format editor, which share the block-and-connection machinery.
4. The process editor's graph, with the transition order made visible.
5. The run dialog and the results browser.

Deferred, deliberately: the code-block path of section 4.3; 3-D views; anything to do with
importing a network from a live device; collaborative editing.

## 6. Build, and the one external dependency this project does not yet have

Qt 6 Widgets, and nothing else from Qt. No QML, no Quick, no WebEngine: a desktop tool whose
canvas holds thousands of items wants the widget stack and the graphics view, and every one of
those three would add a large dependency for something this does not need.

`sim/ui/core` is in the ordinary build and the ordinary `ctest` run. `sim/ui/app` is behind
`-DNETLAB_BUILD_UI=ON`, default OFF, and the build must configure and pass with Qt absent -
which is the state of the project server today, where the Qt 6.10.2 runtime libraries are
installed but the development packages are not.

Licensing: Qt 6 under LGPL v3 is compatible with this project's position in `sim/CONTRACT.md` as
long as it is dynamically linked and nothing from Qt's source is copied into this tree. We link
against the system Qt and do not vendor it. This is the first time the project depends on
anything outside the standard library and its test framework, and that is a decision the contract
should record rather than have inferred from a CMake line.
