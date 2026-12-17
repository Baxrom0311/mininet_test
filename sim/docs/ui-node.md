# The node model editor and the packet format editor

Status: built and tested, 2026-12-12, branch `sim/ui-node`. Directory `sim/ui/app/node`, library
`netlab_ui_node`, tests `netlab_ui_node_tests` (headless, `QT_QPA_PLATFORM=offscreen`). Two
editors in one directory, the way `sim/ui/app/run` holds the run dialog and the results viewer.

The project canvas (`sim/docs/ui-canvas.md`) draws the network. This piece draws what is INSIDE
one node, and the shape of the packets that travel between them. Without it the product's central
workflow — build a node out of modules, give a module a process model, define the packet it sends
— cannot be done at all.

`sim/docs/ui-frame.md` sections 1 to 4 are the contract both editors are written against, and
`sim/docs/ui-core.md` section 2.2 is the command set they use. Section 3 below is the decision
both of these editors face and nothing else in the interface does; section 9 is what an
adversarial review of it found, and section 11 is the honest list of what is not done.

---

## 1. What the two parts own, and what they do not

| the frame owns | the node editor owns | the packet editor owns |
|---|---|---|
| the window, the tabs, the menu bar, the status area | one tab: the diagram of one node model | one tab: the field stack of one packet format |
| the open document and its path | which node model is open | which packet format is open |
| the undo history (`Edit > Undo`) | nothing about history | nothing about history |
| `File` new / open / save | nothing about files | nothing about files |
| continuous validation and its read-out | saying why an edit was REFUSED | saying why an edit was REFUSED |
| the shared attribute inspector | a module's attributes (see 4.6) | — |

Inside the library the split is the canvas's: `NodeDiagram` and `FieldStack` are **views** — they
own which object is open, the zoom, the scroll position, what is picked and the gesture the
pointer is in the middle of — and `NodeEditor` and `PacketFormatEditor` own everything about the
**document** that the frame does not: which commands a gesture turns into, the names new objects
get, and what the user is told.

Neither view owns any geometry. Where a box is, where a wire runs and what is under a point are
`ui::layout_of_node_model`, `ui::module_at`, `ui::wire_at` and `ui::layout_of_packet_format` in
`sim/ui/core`, computed over the model with no widget in sight — so the arithmetic that decides
what a click lands on is checked in a suite that needs no display (`netlab_ui_core_tests`, 23
cases of it). That is `sim/docs/ui-canvas.md` 3.3's rule, and section 3 below is why it matters
more here than it did there.

## 2. The interaction model

**The node editor.**

- a **click** on a box picks the module: the kind combo, the process-model combo and the
  attribute list follow it, and the selection is reported to the frame as
  `Selection::Kind::Module` with the node model as its container;
- a **click** near a wire picks the connection and selects its row in the connection table;
  picking a row in the table picks the wire. A box beats a wire, which is the canvas's
  precedence rule (`ui::hit_test_all`): a line that merely passes nearby is not what the user
  was aiming at;
- a **plain drag** of a box **moves** it — `ui::MoveModule`, one undo entry per drag however many
  mouse events it took (section 3, and 4.5 for the coalescing);
- a **Shift+drag** from one box to another is a connection — one `ui::Connect`, one undo entry. It
  was a plain drag until 2026-12-17, when a module gained a position of its own and the plain drag
  became the move; Shift is read at the press, so letting go of the key halfway through does not
  change what the gesture is. What KIND of wire it is and what indices or statistic names it
  carries come from the Connections form, which the drag then fills in with the two modules it
  joined, so the next connection starts from where the last one left off;
- a **Shift+drag that lands on nothing** says so in the status line and changes nothing. One that
  ends inside the box it started in is a selection and nothing else: a module may stream into
  itself and the engine allows it, but a drag that starts and ends in one box is a wobbled click
  far more often than it is a deliberate self-connection. The `Connect` button makes one of those
  on purpose, from the two module combos, and the loop is drawn as an arc;
- **`Arrange automatically`** puts every module back where the band layout would have it, in one
  undo entry, and says in the status line that it replaced what was there;
- a **double-click** on a box asks for a new name;
- `Ctrl` + **wheel** zooms, the scroll bars pan, `Zoom to fit` fits the whole diagram.

**The packet editor.**

- a **click** on a row picks the field. The whole row is the target, not just the coloured box: a
  1-bit field is twelve pixels wide and a user aiming at its label would otherwise hit nothing;
- a **drag** up or down the stack reorders the field — one `ui::ReorderField`, one undo entry,
  with a line showing where it would land while the drag is in flight. A drag that drops the
  field where it already is emits no signal at all, so no command is built and **there is no undo
  entry**;
- `Move up` / `Move down` do the same thing one step at a time, for a user who would rather not
  drag, and are switched off at the ends rather than submitting an edit `ReorderField` refuses;
- `Add field` **appends**, because a field's position is its position in the header: inserting one
  in the middle is a different packet on the wire. The status line says so;
- `Apply to field` is the one button that changes a field: a type change becomes
  `ui::SetFieldType` (which carries the width and the `format_ref` with it, because no width is
  legal for every type) and a width change alone becomes `ui::SetFieldWidth`, so the undo menu
  says which of the two the user did.

**Nothing in either editor raises a dialog**, with one exception: the rename prompt, which is a
function a test replaces (`NodeEditor::set_name_prompt`) exactly as the frame's four choosers are
(`sim/docs/ui-frame.md` 5.1). Everything else is a label, because a model is *allowed* to be
invalid while it is being built and a tool that interrupts you about it is a tool you stop using.

---

## 3. GEOMETRY: WHERE A MODULE IS DRAWN

**A module carries its own position, and the band layout is the arrangement a node model is given
when it has none.** Decided 2026-12-14 in `model-authoring.md` section 4a, built 2026-12-17; 4a.1
there is what was built and section 6 item 6 there is the reasoning for the unit, the clamp, the
per-module flag and the `Arrange automatically` command. In this editor that means:

| | |
|---|---|
| stored | `model::Module::x`, `::y`, `::has_position` — the centre of the box, in layout units (pixels at 1:1), `.nlm` **format minor 1** |
| the gesture | a **plain drag** of a box moves it; **Shift+drag** draws a connection, which is the gesture that used to be plain |
| the command | `ui::MoveModule`, coalesced by `DocumentHost::submit_coalescing` so one drag is one undo entry |
| giving up an arrangement | `Arrange automatically` (`node.arrange`) → `ui::ArrangeNodeModel`, one undo entry that restores every previous position, including which modules had none |
| a module with no position | laid out by the band layout below, in a block **under** everything that is placed |
| the band guides | drawn only while `NodeLayout::placed == 0`, i.e. while the whole diagram is the computed arrangement |

The rest of this section is **how the band layout works**, which is unchanged and still runs: it
is what a newly created node model is given, what a document written before positions existed is
given on the way in (`ui::Document::open`, counted by `arranged_on_open()`), what fills the gaps
under a hand-arranged diagram, and what `Arrange automatically` stores. It is not a fallback and
it is not dead code. **There is never a module being drawn whose geometry is unknown.**

### 3.0 What this section decided first, and why the verdict was reversed

Kept because the reversal's price is in it, and because it is the reason the reversal was made in
writing rather than drifted into. The original verdict was that the layout is computed and a module
cannot be dragged. Its argument rested on a premise — that no model in existence has a coordinate —
which was true while every model shipped inside the product and stopped being true the moment a
user could create a node model: the models that then exist are the ones a user arranged, and a user
will build a sixty-four-port switch, where a band layout 193 modules wide is correct and unreadable.
*Measured*, in `netlab_ui_core_tests`: that switch is over 10 000 layout units wide computed and
under 1000 placed by hand, and every one of the 193 boxes stays clickable either way.

What the reversal paid is what "option (b1)" below was priced at, and no more: the schema gained
three appended fields, the loader, writer, validator and JSON codec learnt them, `kFormatMinor`
went to 1, and the question (b1) "has no good answer to" was answered by `has_position` — the
idiom `AttrDef::has_range` already uses. "Option (b2)", the side-car in `Model::extensions`, was
**not** taken and its five-commands-and-a-rename cost was not paid: a position lives on the module
record, so `RenameModule` carries it without knowing it exists.

The document format had **no geometry** for the things these two editors draw, and for one of them
it still has none: `model::PacketField` has no position, its order in the list *is* its position,
and nothing above applies to the packet-format editor.

### 3.1 How the band layout works

`ui::layout_of_node_model` is a pure function of the model — of its stored positions and, for
every module that has none, of this:

- **five bands, top to bottom**, by module kind. `sim/docs/spec-ui.md` 4.2 fixes the two ends —
  "receivers at the bottom, transmitters at the top is a convention, not a rule" — and the three
  in between follow the packet's path through the node: a generator feeds the stack that ends at a
  transmitter, so it is in the transmit half; a sink consumes what arrived through a receiver, so
  it is in the receive half; a processor, a queue or an `other` can be in either path, so they are
  in the middle. The bands are `transmitters, generators, processors and queues, sinks,
  receivers`;
- **column by position in `NodeModel::modules`**, left to right, bands **left-aligned** rather
  than centred. That is stability over prettiness: a centred band moves every box in it when a
  module is added, and a user who adds a twelfth processor does not expect the other eleven to
  slide;
- a wire's ends are on the **boundaries** of the two boxes, not at their centres, so it does not
  run across the box it starts in; parallel wires in one lane are separated by a perpendicular
  offset, measured along the **lane's** direction and not the connection's, so that a wire drawn
  the other way round is beside its neighbours rather than exactly on top of one (it was, in the
  first version — the offset and the perpendicular both negated and cancelled; there is a test);
- a module that streams into itself gets an arc, one step further out per extra loop;
- a wire naming a module that is not in the node model — which the validator refuses and which
  this editor holds for the moment between two commands — is **unresolved**: no position, not
  drawn, and still in the connection table, because a connection the user cannot see is a
  connection they cannot delete.

For the packet format there is nothing to decide: a field's position is its index, and the drawing
is a stack in that order with each box's width proportional to the field's width in bits. Half of
this piece could not have taken option (b) at all without inventing a second, contradictory notion
of where a field is.

### 3.2 What the format change cost, as priced before it was made

(b) is "the format gains geometry". It had two forms, both priced here in 2026-12-13; **(b1) is
what was built**, on 2026-12-17.

**(b1) a new field in the `.nlm` schema.** `Module` gains `x` and `y`. That is a format change:
the FlatBuffers schema, the loader, the canonical writer, the validator, the JSON codec behind
`netlab dump` / `netlab pack`, `kFormatMinor`, and a decision about every `.nlm` that already
exists — which must still open, and must be laid out by the decoder itself, which is option (a)
written a second time as a fallback. The canonical-bytes promise survives (the writer calls
`b.ForceDefaults(true)`, so every field is written at its default), but the rule the encoding
lives by — *one shape, canonical bytes, same machine same bytes* — then has to answer a question
it has no good answer to: a module at (0, 0) and a module whose position has never been set are
the same bytes and must mean different things, because the first is a position the user chose and
the second is "lay me out". Option (a) has that question answered for free.

**(b2) a side-car in `Model::extensions`.** No schema change: a `NamedValue` tree under, say,
`ui.node_layout`, keyed by node model and module name. It costs more than it looks:

- `Model::extensions` is a `NamedValue` list and the writer **sorts** those by name, so canonical
  bytes do survive — but nothing else does. The validator does not check it, so it is the one
  part of a `.nlm` that can be arbitrarily wrong without the document being invalid;
- it is keyed by **name**, and five commands move names: `AddModule`, `DeleteModule`,
  `RenameModule`, and the node-model-level edits a later editor will add. Each one would have to
  carry the geometry edit inside itself — in `sim/ui/core`, with its own revert — or a deleted
  module's position would be resurrected by the undo of something else, and a renamed module would
  jump to wherever an older module of that name used to be. That is five commands changed and five
  more apply→revert→compare tests, before a single box can be dragged;
- a document produced by `netlab pack` from JSON, or by the EMA generators outside this repo, has
  no side-car at all, so (a) is needed anyway as the fallback for those.

So (b) is "write (a) first, then write five more commands and a format decision on top of it".
(a) is what (b) would need as its floor, and the wave of 2026-12-13 built the floor. The wave of
2026-12-17 built (b1) on it, and the floor is still load-bearing: everything above is what runs
for a module with no position of its own.

### 3.3 What a computed-only layout cost, which is what dragging bought back

Written when the user could not arrange the diagram. It is kept because each item below is now
either fixed or still true, and which is which is the honest account of what dragging bought:

- ~~two wires that cross cannot be separated by moving a box.~~ **Fixed by the drag.** The lane
  offsets still only separate wires between the *same* pair of modules; two unrelated wires that
  cross are now separated the way a user expects to separate them, by moving a box;
- a wire between two bands that are not adjacent runs across the band between them and may pass
  over a box there. **Still true, and now also true of two hand-placed boxes with a third between
  them.** The boxes are painted **last**, so it reads as passing behind them, and the box wins the
  hit test. That is a stated rule with a test on it (`test_robustness.cpp`, "a wire that crosses a
  box loses the click to the box"), not an accident. Orthogonal routing is in section 10;
- ~~a user who wants their own arrangement cannot have it here yet.~~ **Fixed**, and as (b1), not
  as the (b2) this predicted.

And these are what the computed layout bought, each of which the stored position had to answer
for before it could be built:

- *"the layout is a pure function of the model"* — it still is. A position is part of the model,
  so two people on two machines looking at one file still see the same diagram;
- *"there is nothing to save"* — there is now, and that is the cost 4a priced: moving a box is an
  edit, with an undo entry, a modified flag and a validity question (the validator asks a
  coordinate to be finite). What keeps it from being forty edits is `MoveModule::absorb`;
- *"the order the layout is keyed on survives the file"* — unchanged and still relied upon, both
  for the modules that have no position and for the correspondence between a module and its stored
  one, which is by **list position**, not by name;
- *"a node model is not a drawing of a place; it is a stack"* — still the reason the band layout
  is the starting arrangement rather than an empty sheet, and still what a user gets if they never
  drag anything.

The list as it was written, for the record:

- the layout is a **pure function of the model**, so two people on two machines looking at one
  file see the same diagram, and a figure in a document stays true;
- there is **nothing to save**, so no undo entry, no modified flag and no validity question comes
  from moving a view;
- the order the layout is keyed on **survives the file**: `sim/modules/model/src/writer.cpp`
  sorts only `NamedValue` lists, so `NodeModel::modules`, `NodeModel::connections` and
  `PacketFormat::fields` come back in the order they went out. A save and a reload do not move a
  box, and there is a test that opens the written `.nlm` and checks it;
- a node model is not a drawing of a place; it is a **stack**. Its modules have roles, and the
  role is what decides where the box belongs. What a user does with the freedom to place modules
  by hand is approximately what `band_of` does for them.

---

## 4. The decisions that could have gone another way

### 4.1 The layout lives in `sim/ui/core`, not in the widget

It would have been shorter to work the boxes out inside `paintEvent`. It would also have put the
only part of these editors that can be checked arithmetically behind a widget, which is exactly
what `sim/docs/ui-canvas.md` 3.3 records fixing for `position_of` after it had already caused one
defect. `ui::layout_of_node_model` and `ui::layout_of_packet_format` are Qt-free, in the ordinary
build and the ordinary ctest run, and 23 of this piece's test cases are in
`netlab_ui_core_tests`, where a failure cannot be blamed on Qt.

### 4.2 The two wire kinds are drawn differently, and labelled with different things

`model::Connection` carries both a `src_index`/`dst_index` pair and a `src_stat`/`dst_stat` pair,
and exactly one of them is meaningful per connection — `ui::Connect` refuses the other
combination outright. So:

- a **packet stream** is a solid line with an arrow head at the destination, labelled `0 → 1`,
  its two stream indices. `sim/docs/spec-ui.md` 4.2 insists on that label by name, because
  getting a stream index wrong is the single most common way to build a node model that compiles
  and does nothing;
- a **statistic wire** is dashed, has no arrow head, and is labelled with its two statistic
  names.

The same distinction runs through the connection table (its last column says indices for one and
statistic names for the other) and through the form: choosing `statistic wire` switches the index
spin boxes **off** and the statistic fields on, because a statwire with a non-zero index is
`IndexOutOfRange` and a stream with statistic names is `ValueInvalid`. A form that offered an
edit which is always refused is a form the user learns to ignore.

### 4.3 A refusal is reported from the return value, in the user's words

`DocumentHost::submit` sends **no notification** when it refuses, so a view that waited to be
told would show a widget holding a value the document does not have. Both editors therefore read
the return value, say something, and put the widget back from the model.

`SetModuleKind` is the hard case and the one earlier reviewers of this project flagged. It folds
four situations into two error values:

| what is in the way | what the command returns | what the editor says |
|---|---|---|
| the module runs a process model the new kind may not hold | `KindInvalid` | names the process model and says to clear it first |
| the new kind is a processor and the module has no process model | `KindInvalid` | says a processor must run one |
| a packet stream leaves or arrives at the module and the new kind cannot carry it | `KindInvalid` | names the **stream**, says which direction, and says to disconnect it first |
| a **link** names the module as its port, and only a transmitter or a receiver may be one | `InUse` | names the link and the node it is at, and says what a port may be |

`NodeEditor::why_kind_refused` works out which, by reading the model — which an editor may do —
and falls back to the command's own word when it cannot tell. It is only ever called **after** a
refusal has already happened, so it cannot disagree with the command about whether an edit is
legal; the worst it can do is explain the wrong one of several reasons. The alternative was
showing the user `KindInvalid`, which is not something anybody can act on. The last row is the
one that matters most: the link is in a different editor entirely, so the message has to say
where to go.

The same treatment is in `AddModule`, `SetProcessModel`, `Connect` (five distinct messages),
`AddField` and the widths (`PacketFormatEditor::why_width_refused`, one message per field type,
because `ValueInvalid` covers four different rules).

### 4.4 Nothing is held across a change

Every name either editor holds is looked up again after every notification and survives finding
nothing: the picked module, the picked connection, the selected field, the module a connect drag
started from, and the field a reorder drag started from. A rename **moves** a name and a delete
takes one away.

One thing in these editors is held as an **index** and not a name, and the sentence above used to
claim otherwise: the row the module attribute list is on is `QTableWidget::currentRow()`. A
module's attributes have no name a command can address them by *in the view* - `Clear attribute`
reads the row and takes the name from the model at that row - so after an edit that removes an
earlier attribute, that row is a different attribute. It is safe rather than right: the table is
rewritten in place, every row of it keeps its index, and the highlight the user can see moves
with the index, so the row the editor acts on is always the row that is highlighted. Nothing
reorders a module's attributes (`SetModuleAttr` appends or replaces in place, `ClearModuleAttr`
erases at an index and its revert inserts at the same index), which is the only reason a stale
index cannot silently point somewhere else.

Two places where holding a name is more than a formality:

- a **rename** is the one edit where the selection is deliberately carried: the editor knows the
  new name, because it is the one that asked for it, so it re-picks the module under its new name
  rather than dropping the selection. `sim/docs/ui-frame.md` 3.1 explains why the frame cannot do
  that in general — a command cannot say what it renamed — and why an editor that made the rename
  can;
- a **gesture in flight** holds a name, not a position or a pointer. `FieldStack` re-resolves the
  dragged field's position on every mouse move and ends the drag if the field has gone; a
  position would be pointing at somebody else's field by then.

### 4.5 One gesture is one undo entry, by construction for a field and by coalescing for a module

The canvas needed `Document::run_coalescing` because dragging a node emits a move per mouse event.
A **field** drag does not: it only *previews* while the pointer moves, and the single
`ReorderField` is built on release, so that gesture is one command by construction. A **module**
drag does, since 2026-12-17 (section 3): every mouse-move submits a `ui::MoveModule`, the first
through `submit` and the rest through `submit_coalescing`, and `MoveModule::absorb` folds them into
the first — keeping the position the drag *started* from, which is what makes the undo put the box
back where it was rather than where it was halfway through. A gesture that would change nothing
still emits no signal, builds no command and leaves no undo entry. Tests drive twelve-, ten- and
forty-step drags and then assert that **one** undo puts the model back and that nothing is left to
undo.

### 4.6 The module attribute list is this editor's own, and that is not a property sheet

`sim/docs/ui-frame.md` 4 says: do not write a property sheet, the frame has one. It is driven by
the **schema** — `AttributeInspector`'s rows *are* a `model::AttrDef` list. A module's attributes
have no schema in this format: `model::validate` checks their names and the shape of their values
with `check_named_values` and nothing else. There is no `AttrDef` list anywhere for a module, so
the shared inspector has nothing to build a sheet from and shows an empty one for
`Selection::Kind::Module`, which `ui-frame.md` 8 already lists as not done.

So the node editor owns a small three-column list — name, type, value — which is the **data**,
not a projection of a schema. Its rules are copied from the frame's sheet on purpose rather than
loosened: a value that does not parse as the row's kind is **not an edit at all** (no command, no
dialog, the widget goes back to what the document holds), and `nan`, `inf` and `-inf` count as not
parsing even though `QString::toDouble` accepts them, because `model::check_value` requires a
double to be finite and a NaN would leave the document unsaveable. There is a test for each.

The **five** scalar kinds are editable in place, which is one more than the four the "New
attribute" form offers: an `Enum` value already in a document can be retyped, because its value
is a symbol and a symbol is text. It needs its own rule for exactly the same reason `nan` does,
and the first version of this editor did not have one. `model::check_value` sends an `Enum`
through `check_name`, so an **empty** symbol, one over `kMaxNameLength` (256 bytes) or one
carrying a control character leaves the document unsaveable just as surely as a NaN does — and a
module's attributes have no schema, so nothing between the keyboard and the document would have
stopped it. `parse_value` refuses all three as "not a symbol", no command is submitted and the
cell goes back; there is a test per case (`tests/test_fidelity.cpp`).

A list or a compound value is **shown and not offered**: editing one needs the kind of tree the
frame's inspector is, and there is no schema here to build one from.

The selection is reported to the frame anyway, so that the day the inspector learns about modules
it works, and so that a selection means the same thing in every tab.

### 4.7 A process model is chosen, never typed

`process_box_` offers exactly the document's process models plus `(none)`, and it is **disabled**
for a kind that may not hold one. `SetProcessModel` refuses an unknown name, a kind that may not
have one, and clearing a processor's — and all three are either impossible to ask for or reported
in words.

### 4.8 A new connection gets a generated name, and cannot be renamed

`fresh_connection_name()` produces `conn_1`, `conn_2`, ... because `model::Connection::name` has
to be unique within the node model and there is no `RenameConnection` command in `sim/ui/core`.
Adding one would be a command and its tests; it is in section 10 rather than invented here.
`fresh_module_name()` is the same for `module_1`, and both sort the existing names and binary-search
rather than scanning per candidate — a scan per candidate is quadratic in the number of objects,
and a node model with hundreds of modules is a node model a generator wrote.

### 4.9 `QHeaderView::Interactive`, and no cell widgets

Both tables resize their columns `Interactive` and stretch the last one. `ResizeToContents`
re-measures every row of the table on every change, which is the quadratic the run editor's cost
review found (`sim/docs/ui-run.md` 7.4). Neither table holds a **cell widget** either, which is
the leak that review found: `QTableWidget::clearContents` takes the items of a row and leaves its
cell widget behind. These tables are items only, and they are not cleared at all — see 7.2.

---

## 5. The frame's contract, kept

| the rule | where |
|---|---|
| the only access to the document is `model()`, `validity()`, `submit()` | nothing in `sim/ui/app/node` names `ui::Document` or a non-const `model::Model`; every change is a `ui::Command` |
| an edit the command set cannot express is a new command in `sim/ui/core` | `ui::ClearModuleAttr`, with its own tests (section 6) |
| hold names, never indices or pointers | 4.4 |
| never submit a command from inside `document_changed` | both handlers only read and rebuild; the test "one edit is announced once and answered with no edit of our own" pins it |
| one gesture is one undo entry; a gesture that changes nothing is none | 4.5 |
| actions are built once, in the constructor | both constructors; the frame asks for `menu_actions()` once |
| `Metadata` is ignored | `if (scope == ChangeScope::Metadata) return;` in both, and MEASURED at 0.000 ms (section 7) |
| tests run headless in ctest, driven by real events | `QT_QPA_PLATFORM=offscreen`, `QApplication::sendEvent` |
| registered so that `netlab-studio` contains the editors | `sim/ui/app/frame/CMakeLists.txt` and `main.cpp`, proved in section 8 |
| Qt only inside `sim/ui/app` | `sim/ui/core/src/node_layout.cpp` includes no Qt header; `netlab_ui_core` still builds and passes with Qt absent |

## 6. What was added to `sim/ui/core`

**Two more commands, 2026-12-17.** `ui::MoveModule(node_model, module, x, y)` and
`ui::ArrangeNodeModel(node_model)`, section 3. `MoveModule` refuses a non-finite coordinate with
`ValueInvalid` and clamps a finite one to `ui::kLayoutCoordLimit`, answers `NothingToDo` only when
the module is *already placed* at that exact point — placing an unplaced module where it happens to
have been drawn is a real edit — and its `absorb` makes a drag one undo entry while keeping the
position the drag started from. `ArrangeNodeModel` records every previous position *and whether
there was one*, so its revert restores "this module had no position" as faithfully as it restores a
coordinate. Both tested apply → revert → whole-model compare equal, through `ui::Document` as well
as directly. `ui::layout_of_node_model` gained a `ui::LayoutMode`, and `ui::computed_module_positions`
is the one function that turns the computed arrangement into something storable — deliberately
separate from any mutation, so a pure query stays a pure query.

**One command.** `ui::ClearModuleAttr(node_model, module, attr)` — the module form of
`ui::ClearAttr`. It is needed because `SetModuleAttr` alone cannot undo itself from the user's
side: a module's attributes have no schema, so there is no default to set a value back to, and
"not assigned" is a state only a delete can reach. Without it an attribute typed into a module by
mistake could be changed for ever and never removed. `NothingToDo` when the module does not assign
it, which `command.hpp` says a view must treat as success with nothing to say. Tested apply →
revert → **whole-model compare equal**, through `ui::Document` as well as directly, plus both
"no such node model" and "no such module", plus the round trip against `SetModuleAttr`.

**Three queries**, all Qt-free and all with their own tests:

- `ui::layout_of_node_model` / `module_at` / `wire_at` — section 3;
- `ui::layout_of_packet_format` — each field's width, including a carried format's, and its share
  of the widest field;
- `ui::format_widths(m)` — every format's width in **one** pass over the format graph, parallel to
  `Model::packet_formats`. `format_width` is a walk, so asking it per field is that walk per
  field; this shares the memo across the roots. `format_width` is now a single-root call into the
  same walk, so there is exactly one width rule in the tree, and the two agree for **every**
  format of **any** document — which they did not when this was first written. Sharing one rule
  is not the same as giving one answer: the two functions seed that shared memo in different
  orders (`format_width` from the format asked for, `format_widths` from the first format of the
  document), and **inside a cycle the order decides which member accumulates the other's bits**.
  With `a` carrying `b` carrying `a`, a walk rooted at `a` reported 24 bits for `a` and a walk
  over the document reported 8, so the ruler and the box drawn under it disagreed on one screen.
  A format that reaches a cycle now reports **no width at all** — `bits` 0, `variable` false,
  `cyclic` true — which is both what the editor already says in words ("CONTAINS ITSELF: this
  format has no finite size") and the only answer that does not depend on where the walk started.
  `cyclic` itself was always order-independent: it means "reaches a cycle", which is a property
  of the graph. The test is a cycle whose members have widths of their own; the test that was
  here before used a cycle of two empty formats, where both answers are zero and the
  disagreement cannot show.

**Three `describe` overloads** for `model::ModuleKind`, `model::FieldType` and `model::ConnKind`,
so that there is one spelling of "queue" and a status line and a combo box cannot disagree.

## 7. Tests

`netlab_ui_node_tests`: **79 cases, 1320 assertions**, measured by running the binary at this
revision. Catch2 with its own `main()` (a `QApplication` has to exist before the first widget),
`QT_QPA_PLATFORM=offscreen` on the ctest test and defaulted in the binary. Plus **25 cases, 180
assertions** in `netlab_ui_core_tests` for the layout and the new command. (The review that
followed this piece added 8 cases here and 2 there; it was 71/1074 and 23/169 when it started.)

Everything is driven by posting real Qt events at the views — `QApplication::sendEvent` to the
scroll areas' viewports, which is where a `QAbstractScrollArea` receives them — or by the widgets'
own signals. Nothing calls a slot of either editor directly: a slot called by hand skips the
widget's own state machine, so a disabled button still "works" and a connection that was never
made passes every assertion.

| file | what it is for |
|---|---|
| `tests/test_node_editor.cpp` | 33 cases: the diagram, the selection, every command, every refusal message, the two kind traps, the rename, the drag gestures, the attribute list, `File > New`, zoom |
| `tests/test_packet_editor.cpp` | 19 cases: the box widths and their ratios, the ruler's three statements, add/delete/retype/resize/reorder, the drag and its preview, the cycle, `File > New` |
| `tests/test_robustness.cpp` | 12 cases: see below |
| `tests/test_cost.cpp` | 7 cases: section 7.2 |
| `tests/test_fidelity.cpp` | 8 cases, from the review: section 11. One question — does what the user SEES match what the document HOLDS, and does what the editor SUBMITS mean what the user DID — asked of every place where the answer turned out to be no, plus the two coverage cases that found nothing (every gesture's undo, and every gesture that changes nothing) |
| `tests/node_fixture.hpp` | a **valid** document — it is written as a real `.nlm` by one of the tests — with a module in every band, both wire kinds, a module a link names as its port, and a second node model with a module of the same name |

One thing in the fixture is worth knowing before reading the tests: the trap case changes `tx`
from a transmitter to a **queue**, not to a processor. A processor would be refused one step
earlier, for having no process model, and would never reach the link check at all. The first
version of that test did exactly that and passed for the wrong reason.

What `test_robustness.cpp` covers, all of it a shape `model::validate` refuses and `ui::Document`
holds anyway:

- two modules of one name: both drawn, in columns of their own, neither hiding the other;
- a connection with a dangling end: listed, selectable, deletable, not drawn;
- a wire crossing a box: the box wins the click (the stated rule of section 3);
- an empty node model, an empty format, and a document with neither;
- a name the file format cannot carry: a control character, and 257 bytes;
- a field carrying a format that is not there;
- a chain of **4000** carried formats — one stack frame per link is not a stack this process has;
- a 200-module node model, zoomed to fit, still hit-testing correctly at the far end;
- a hundred rounds of edit → undo → redo → undo, ending exactly where it started;
- the document **replaced** underneath both editors by `File > Open` of the written `.nlm`: both
  selections dropped by the frame before anyone was told, both editors rebuilt, and the module
  and field ORDER checked after the round trip, because that order is what the computed layout is
  keyed on;
- a file that is **not** a model, refused by name — the negative control for section 8.

### 7.1 What was run

| | |
|---|---|
| GCC 15.2, development build (unoptimised, ASan+UBSan) | `netlab_ui_node_tests`, `netlab_ui_core_tests`, `netlab_ui_frame_tests`, `netlab_ui_canvas_tests` — all pass |
| GCC 15.2, optimised (`-DNETLAB_SANITIZE=OFF -DCMAKE_BUILD_TYPE=Release`) | `netlab_ui_node_tests`, `netlab_ui_core_tests` — all pass |
| Clang 21.1, development build | `netlab_ui_node_tests`, `netlab_ui_core_tests` — all pass |
| `netlab_ui_node_tests` run 8 times consecutively, plus `--order rand` | no failure |
| TSAN | **not applicable**: this library starts no thread, and the one timer-free gesture state it has is on the GUI thread |
| the whole `ctest` suite | **not** re-run from this branch; the two long validation gates take about forty minutes between them and nothing here touches a module they cover. What was run is the four UI suites above |

Each of the two independent reviews of this piece re-ran the suites after its own fixes, and both
sets are kept because the two reviews ran different things: the correctness review ran the five UI
suites and the cost review ran the whole tree bar the two long validation gates.

**The cost review (7.4):**

| | |
|---|---|
| GCC 15.2, development build | all five of `netlab_ui_core_tests`, `netlab_ui_frame_tests`, `netlab_ui_canvas_tests`, `netlab_ui_run_tests`, `netlab_ui_node_tests` pass (`ctest -R netlab_ui_`, 114 s) |
| GCC 15.2, `-O2`, `-DNETLAB_SANITIZE=OFF` | the same five pass (29 s) |
| Clang 21.1, development build | `netlab_ui_core_tests` (7061 assertions) and `netlab_ui_node_tests` (1169) pass |
| `netlab_ui_node_tests "[review-cost]"` run four times consecutively in each of the two GCC builds | no failure; the three growth factors it asserts on stay inside a factor of two of each other across runs |
| `ctest` on everything but the two long validation gates | **35 of 35 suites pass**, 652 s with `-j6` |

The flakiness that was found and fixed was one of the review's own tests, not the piece's: the
ratio of two separately-measured medians (`layout_of_packet_format` against `format_widths`)
wandered across its bound once in three runs, because this machine's load moves between one median
and the next. The two measurements are now interleaved and the ratio taken per round
(`med_ratio`), which holds it at x1.25 - x1.28.

**The correctness review (section 9):**

| | |
|---|---|
| GCC 15.2, development build | `netlab_ui_node_tests` (79 cases), `netlab_ui_core_tests` (159 cases), `netlab_ui_frame_tests` (43), `netlab_ui_canvas_tests` (47), `netlab_ui_run_tests` (46) - all pass |
| GCC 15.2, optimised (`-DNETLAB_SANITIZE=OFF -DCMAKE_BUILD_TYPE=Release`) | `netlab_ui_node_tests`, `netlab_ui_core_tests` - all pass |
| Clang 21.1, development build (ASan+UBSan) | `netlab_ui_node_tests`, `netlab_ui_core_tests` - all pass |
| `netlab-studio` | rebuilt, and both checks of section 8 re-run: the packed fixture opens with no diagnostic and the negative control is still refused by name |
| `netlab_ui_node_tests` three times with `--order rand` | no failure |

Neither table is the figure for the MERGED tree, which carries both reviews' fixes; that one is in
the pull request that merged the second of them.

### 7.2 What one interaction costs, and where the cost was

`tests/test_cost.cpp` prints every figure it measures, so the numbers below can be reproduced by
running the binary. The documents are the three dimensions these editors can be big in, and they
are **not** the project canvas's dimension: a document with 2000 nodes in it costs these two
editors nothing at all, because neither reads `Model::nodes` except to resolve a link's port for
one refusal message.

**One notification, development build (GCC 15.2, unoptimised, ASan+UBSan), both editors told:**

| the document | `Edited` | `Metadata` | `Reloaded` |
|---|---|---|---|
| 1000 modules, 999 connections, 1000 formats, 500 process models | **20.7 ms** | **0.000 ms** | **52.8 ms** |

`Metadata` is at the clock's resolution, which is the point: it is the file path moving and
neither editor reads the path.

**Is anything quadratic.** Three dimensions, each over a range, and the quantity is the cost PER
OBJECT — flat for a linear cost, multiplied by the range for a quadratic:

| dimension | measured | shape |
|---|---|---|
| modules, 250 → 2000 (eight-fold) | 0.0174 → 0.0201 ms per module | **×1.15** — linear |
| the library: formats and process models, 250 → 2000 (eight-fold) | 0.574 → 2.822 ms per notification | **×4.91** — sub-linear |
| chained formats sharing their sub-formats, 250 → 1000 (four-fold) | 0.0145 → 0.0164 ms per format | **×1.13** — linear |

The third is the one that would have been exponential: a format graph is a graph and not a tree,
so *n* headers each carrying the previous one twice have 2ⁿ paths through them. `format_widths`
visits each format once.

**Three costs that were found by measuring and then fixed**, development build, before → after:

| what it was | before | after |
|---|---|---|
| the packet editor's notification on a 2000-format document: `format_widths` and a by-name index over the whole document, for a format that carries nothing | **10.5 ms** | **2.9 ms** |
| the shape check that stops a combo box being rebuilt: `names_of(...)` allocated one string per object of the library on every notification, to compare against the stored list | (inside the figure above) | compares in place, no allocation |
| the connection table: `clearContents()` and a fresh `QTableWidgetItem` per cell is five thousand items per edit on a 1000-module node model | 24.4 ms | 22.3 ms |
| the lane map in the layout: `std::map` keyed by a pair of `std::string` copies two strings per connection per repaint | 22.3 ms | **20.7 ms** |

The first is the big one and it is the same lesson the run editor's review recorded from a
different direction: the expensive thing was a pass over the whole document done for a view of one
object. The third and fourth are each worth about 8 %, which is small — they are recorded because
the *shape* was wrong (an allocation per object per edit), not because the number moved much, and
because in the optimised build they are a larger fraction of a much smaller total.

**Other single interactions, development build:**

| | |
|---|---|
| one click on a 1000-module diagram (hit test + repick + repaint) | 8.5 ms |
| one repaint of a 1000-module diagram | 20.1 ms |
| one repaint of a 2000-field stack | **2.8 ms** — the stack paints only the rows that intersect the viewport, so a long header costs the same to repaint as a short one |
| one notification on a 2000-field format | 1.9 ms |
| adding a module end to end on a 1000-module node model (the command, the frame's revalidation of the whole document, and a rebuild of every editor) | 68 ms |
| one `Edit > Undo` of it | 59 ms |

The last two are dominated by the frame's revalidation of the whole document, which is not this
library's to fix and is the same figure every editor pays.

**The optimised build** (GCC 15.2, `-DNETLAB_SANITIZE=OFF`, Release) — the one an interface ships
as, and about thirty times faster:

| one of these | development | optimised |
|---|---|---|
| a notification of one edit, the big document | 20.7 ms | **0.85 ms** |
| a notification of `Reloaded` | 52.8 ms | **4.23 ms** |
| per module, 2000 modules | 0.0201 ms | **0.0008 ms** |
| one notification against a 2000-entry library | 2.82 ms | **0.066 ms** |
| one click on a 1000-module diagram | 8.5 ms | **0.89 ms** |
| one repaint of a 1000-module diagram | 20.1 ms | **9.24 ms** |
| one repaint of a 2000-field stack | 2.8 ms | **0.72 ms** |
| one notification on a 2000-field format | 1.9 ms | **0.02 ms** |
| the layout of 1000 chained formats | 8.75 ms | **0.21 ms** |
| adding a module end to end, 1000 modules | 68 ms | **17.8 ms** |
| one `Edit > Undo` of it | 59 ms | **14.9 ms** |

The ratio is 24× on a notification and 90× on a 2000-field format; the two that move least are
the repaint (2.2×, because the offscreen platform's rasterising is not what the sanitizers slow
down) and the end-to-end edit (3.8×, because it is mostly the frame's revalidation of the whole
document, which is somebody else's cost). Every figure in both columns is a run on this machine
while it carried other agents.

The chained-format line is the one the review moved, and it moved because a correctness fix took
a walk away rather than because anything was tuned: `layout_of_packet_format` was calling
`format_width` for the ruler **and** `format_widths` for the boxes, which is the format graph
walked twice, and taking the ruler out of the same memo as the boxes is what made the two agree
(section 6). MEASURED as the best of five consecutive runs of the one cost case, development
build, GCC 15.2, on this machine while it carried other agents: **18.43 ms before, 8.75 ms
after**; the typical run was 29 ms before and 13 ms after, which is why the best of five is
quoted for both rather than one run of each. Optimised, best of one run: **0.21 ms**.

### 7.3 What the suites cost

`netlab_ui_node_tests` takes **8.0 s** in the development build, **2.1 s** optimised and **7.1 s**
under Clang 21.1 (development). Most of it is the cost suite building about a
dozen node models and format graphs of a thousand objects each. The ctest timeout is 300 s, far
above all three, and the four UI suites together run in 44 s on this machine while it carried
other agents. The cost review's own suite (7.4) takes the whole binary to **35.4 s** in the
development build and **11.6 s** optimised: it builds a 20 000-format graph three times and a
4000-node project twice, which is the price of asking the question at a size where the answer is
visible. The 300 s ctest timeout is still eight times the development figure and was left alone.
All five UI suites together run in **114 s** development / **29 s** optimised.

### 7.4 What the cost review found

A second pass over this piece asked one question — *what does this cost on a REAL document, and
what does it do when something goes wrong* — and did not read the code for an answer: it built the
documents that hurt and measured. `tests/test_review_cost.cpp` is what it left behind, and it
exists because **7.2's suite grows the dimensions its author expected to matter**. Each of the
five defects below was invisible to it, and in every case for the same reason: the wrong dimension
was growing.

| what 7.2 grows | what it therefore cannot see |
|---|---|
| modules, with `connections == modules - 1` | a cost per connection, as against a cost per module |
| a repaint at the **zoom-to-fit** scale, the one state in which every box really is on screen | a view that paints what the viewport cannot show |
| the document, between notifications | what a **selection change** costs |
| a node model with no project around it | a refusal that walks the links against the nodes |

#### The five defects

**1. The diagram painted every box and every wire, however far off screen they were.** The bands
are left-aligned with a column per module, so a node model of 2000 modules is 332 014 layout units
wide and the window shows about four of them at the zoom the editor opens at. The other 1996 boxes
were drawn anyway, each costing two `QFontMetrics::elidedText` measurements, and all 4000 wires
with their labels. The project canvas tests every node box and every link against the viewport
(`canvas_view.cpp`) and so does the field stack in this very directory — this one did not. A
repaint is what a drag step, a scroll step and a selection change each are, so the cost was paid on
every mouse move. Fixed by the same rect test the canvas uses, in `paint_boxes` and `paint_wires`.
`NodeDiagram::boxes_painted()` / `wires_painted()` report what the last repaint really drew, so
the fix is held by a **count** rather than by a timing.

**2. A selection change rewrote the whole connection table.** `refresh_connections` filled every
cell and then moved the highlight, and `on_pick_changed` called it — so clicking a module on a node
model with 4000 connections wrote 20 000 cells, not one of which had changed. A connection's row
can only change when the document changes, and a pick is not a document change. Split into
`refresh_connections` (the cells, on a notification) and `follow_pick_in_connections` (the
highlight, on a pick). The test for it is deterministic rather than timed: it writes `TAMPERED`
into a cell behind the editor's back, changes the pick, and checks the text survived.

**3. `NodeEditor::why_kind_refused` was quadratic in the whole project.** To say *which* link is in
the way it walked `Model::links` and, for every link naming the module, scanned `Model::nodes` from
the beginning — and it does not return early when that node runs a different node model, which is
the ordinary case as soon as a module name is shared between two node models (`project()` itself
shares `mac`). `ui::SetModuleKind` asks the same question and was given a `detail::ByName<Node>`
for it by wave 6a's robustness review, which measured 17.8 ms on 2000 nodes and 4000 links; this
explanation of its refusal re-created the scan the command no longer had, so **the refusal was the
expensive half of the refusal**. One keystroke in the Kind combo box on a project of 4000 nodes and
8000 links cost **4.04 seconds** in the development build and 47.5 ms optimised. Fixed with a
lookup-only `unordered_map` built once (never iterated, so it orders nothing; `emplace` keeps the
first of a repeated name, which is the one `find_by_name` and `ByName` both reach).

**4. `layout_of_packet_format` walked the format graph twice, and built the by-name index of
every format in the document even when nothing needed resolving.** `out.total` was a separate
`format_width(m, name)` beside the shared `format_widths(m)` — the same walk over the same graph,
with an index of its own. And `format_width` built that index unconditionally, although the walk
consults it *only* to resolve a field of type `Packet`: most headers carry no sub-format at all, so
most calls were paying a `stable_sort` of the whole document for an answer that is the sum of one
header's own fields. The total now comes out of the shared walk, and the index in `walk_from` is
built on first use. The width rule is still spelt exactly once.

**5. `Zoom to fit` did not fit, and said nothing — and the piece's own test asserted a click no
mouse can make.** Fitting 200 modules in this pane needs a scale of 0.016 and `kMinScale` is
0.125, so the view clamps. It is right to clamp (at 0.0036 a box is half a pixel) and wrong to
stay silent: the command is called "Zoom to fit" and the user is then looking at the left-hand end
of something with no sign that there is a right-hand end. It now emits a `status_message` naming
the clamp and the module count. The test `a node model wider than the window is navigable and
still hit-tests` **passed while asserting that a click at pixel (4141, 6) of a 546-pixel-wide
viewport lands on `q199`** — true of the arithmetic, impossible for a mouse. It now asserts that
the module is off screen, that the status says so, and that scrolling to it makes the click real.

#### The figures, in pairs

Development build = GCC 15.2, unoptimised, ASan+UBSan. Optimised = GCC 15.2, `-O2`,
`-DNETLAB_SANITIZE=OFF`. Every figure is a median of several rounds of a run on this machine while
it carried other agents; where the after-column was measured three times, the spread is given,
because the load on this machine moves a figure by a factor of two and pretending otherwise would
be worse than saying so.

**One interaction on a node model of 2000 modules and 4000 connections:**

| | dev before | dev after | `-O2` before | `-O2` after |
|---|---|---|---|---|
| one repaint, at the zoom the editor opens at | 100.3 ms | **2.3 – 4.5 ms** | 40.4 ms | **0.40 ms** |
| one step of a connect drag | 132.4 ms | **1.8 – 3.0 ms** | 41.2 ms | **0.38 ms** |
| one scroll step | 151.9 ms | **2.3 – 3.5 ms** | 51.7 ms | **0.45 ms** |
| one click (hit test, repick, repaint, the frame's inspector) | 179.0 ms | **12.2 – 19.4 ms** | 67.6 ms | **3.54 ms** |
| one notification of one edit | 107.2 ms | 124 – 153 ms | 4.30 ms | 3.42 ms |
| adding a module end to end | 537.3 ms | 104 – 183 ms | 116.5 ms | **16.3 ms** |
| `File > Open` of it as a packed 451 KiB `.nlm` | — | 386 ms | — | — |

That last row is also the clearest illustration of how much this machine's load matters: the same
open measured **2320 ms** on a run taken while a Clang build of the whole tree was going on beside
it. Every number in this section carries that uncertainty; the growth factors and the painted-object
counts do not, which is why the assertions are written against those.

The notification is the row that did **not** move, and it is listed so that nobody reads the
others as a general speed-up: `document_changed(Edited)` runs the same code before and after, the
two columns differ only by what else this machine was doing, and the remaining cost is the layout
itself — 110 ms of a 146 ms notification measured separately, which is 6000 `std::string`s for the
boxes and the wire labels. Reducing it needs the layout to stop allocating a name per object, which
is a change to `ui::NodeLayout`'s public shape and is left open (section 10, item 11).

**What the last repaint really drew** — a count, so it is the same in both builds:

| | before | after |
|---|---|---|
| 2000 modules / 4000 wires, at scale 1.0 | 2000 boxes, 4000 wires | **4 boxes, 8 wires** |
| the same, zoomed to fit (clamped at 1/8) | 2000 boxes, 4000 wires | **27 boxes, 54 wires** |
| 3 modules, zoomed to fit (scale 1.07, no clamp) | 3 boxes, 3 wires | **3 boxes, 3 wires** |

The last row is the control: on a node model that fits, every box is still drawn. The rule is
"what the viewport can show", not a budget.

**One selection change, 40 modules, against the number of CONNECTIONS** (no repaint in the
timing — a repaint has its own row above):

| | dev before | dev after | `-O2` before | `-O2` after |
|---|---|---|---|---|
| 500 connections | 4.73 ms | 1.1 – 2.2 ms | 0.41 ms | 0.15 ms |
| 8000 connections | **64.30 ms** | **0.8 – 2.1 ms** | 3.60 ms | **0.16 ms** |
| growth over a sixteen-fold range | ×13.6 | **×0.5 – 1.6** | ×8.8 | **×1.10** |

**One refused kind change, with a project around the node model:**

| | dev before | dev after | `-O2` before | `-O2` after |
|---|---|---|---|---|
| 250 nodes, 500 links | 17.0 ms | 3.2 – 5.5 ms | 0.60 ms | 0.14 ms |
| 4000 nodes, 8000 links | **4035.4 ms** | **56.9 – 95.8 ms** | 47.5 ms | **1.93 ms** |
| growth over a sixteen-fold range | **×237.7** | ×10 – 30 | ×79.2 | ×13.9 |

Quadratic over a sixteen-fold range of both lists is about 250 and linear is about 16. The before
column is the first; the after column is the second.

**The packet format layout, on a document holding a chain of 20 000 formats**, with
`ui::format_widths` of the same document in the same run as the unit — which is what the test
asserts against, so that a busy machine moves both numbers together:

| | dev before | dev after | `-O2` before | `-O2` after |
|---|---|---|---|---|
| `format_widths` — one walk, the reference | 209.9 ms | 111 – 220 ms | 2.70 ms | 3.30 ms |
| layout of the top, which carries | 572.4 ms (×2.7) | 140 – 261 ms (**×1.2**) | 7.83 ms (×2.9) | 5.93 ms (**×1.8**) |
| layout of a LEAF, which carries nothing | **55.9 ms** | **0.27 – 0.52 ms** | 0.57 ms | **0.01 ms** |

#### What was measured and found sound

These are not absences of evidence; each is a measurement that is in the suite.

- **The size of the model SCHEMA.** This is the dimension the frame's own attribute sheet was
  quadratic in, and the one its cost test could not see because it grew the wrong thing. A node
  model with **8000 `model::AttrDef`s** costs this editor the same notification as one with none
  (7.35 ms against 7.15 ms): a module's attributes have no schema, so this editor never reads
  `NodeModel::attributes`. Held by a test that grows it.
- **The SELECTION.** There is no multi-select here: the pick is one module or one wire, so there is
  no selection dimension to be quadratic in. The canvas's select-all-and-delete at 337 s has no
  analogue.
- **Recursion.** A chain of 20 000 formats, and a cyclic one, are a loop and not a stack:
  `walk_from` and `contains_format` are both iterative and both memoised. A chain 20 000 deep
  notifies in 263 ms development / 7.0 ms optimised and reports 8 bits, which is the right answer.
- **Memory.** A hundred sessions of add-a-module, undo, redo and `File > Open`, after a twenty-
  session warm-up so that the allocator reaching its working set is not reported as a leak:
  **+0 kB** of RSS in the optimised build. In the development build the figure is dominated by
  ASan's own pools and comes out negative as often as positive (−582 kB to +256 kB per session
  across runs); the optimised figure is the one to believe. Nothing is held: no cell widgets, no
  per-object widgets, and the document's own history is budgeted. The run editor's 2.57 GB and
  80 000 combo boxes have no counterpart here.
- **A gesture in flight while the document is replaced under it.** Press on a module, move, then
  `File > Open`: the drag ends rather than dangling, because `document_reloaded` clears the name
  the gesture was holding and the release finds nothing to do. No command is submitted.
- **Keys the widgets do not handle.** Return, Escape, Space, Backspace and `Delete`, sent as real
  `QKeyEvent`s to the diagram, to both tables and to every text field of both editors, change
  nothing and reach nothing. Neither editor registers a single keyboard **shortcut** — `grep -c
  setShortcut sim/ui/app/node` is 0 — so the run dialog's defect, Return in a text field saving
  the document and starting a simulation, has no analogue here: there is no action for a key to
  reach. What is NOT settled, and is stated here rather than implied: a `QKeyEvent` delivered with
  `QApplication::sendEvent` does not pass through Qt's shortcut map, so these measurements say
  nothing about whether `Delete` pressed with the Node tab current reaches `canvas.delete` or
  `outline.delete`, which both carry `QKeySequence::Delete`
  (`canvas_editor.cpp` and `frame/src/outline.cpp`). Two actions in one window with one shortcut
  is an ambiguous overload that Qt resolves by firing neither, so the canvas's own `Delete`
  may well not work either; settling it needs a key event through the platform layer, which needs
  `Qt6::GuiPrivate`, and adding a Qt module is a dependency decision and not a test's to make
  (the same reason `tests/qt_events.hpp` gives for not using Qt Test). It is the frame's and the
  canvas's question; item 12 below is what it costs this piece.
- **An unbounded table.** The connection table and the attribute table have no row limit, which is
  honest — a connection the user cannot see is one they cannot delete — and both are linear:
  a module with 4000 attributes notifies in 7.2 ms against 2.1 ms for 500 (×3.4 over an eightfold
  range), and 16 000 attributes in 25.6 ms. Measured, not assumed.

## 8. Proof that it runs inside `netlab-studio`

The library is registered in `sim/ui/app/frame/CMakeLists.txt` and `main.cpp` the way the canvas
and the run editor are, so the binary contains both editors:

```
$ nm -C ui/app/frame/netlab-studio | grep -c 'netlab::ui::node::'
476
$ strings -el ui/app/frame/netlab-studio | grep -cE '^(node|packet)\.[a-z_]+$'
50
```

Both counts are from the MERGED tree, with the two reviews of this piece in it. Each review's own
branch gave a different symbol count (471 and 472), which is why the number is re-measured here
rather than carried over from either one.

Opening a real packed `.nlm` — the one `test_robustness.cpp` writes from the fixture, so there is
no second description of the same model anywhere — with no display:

```
$ QT_QPA_PLATFORM=offscreen timeout 12 ./ui/app/frame/netlab-studio /tmp/netlab-ui-node-fixture.nlm
This plugin does not support propagateSizeHints()
exit=124
```

Exit 124 is `timeout` killing a window that is up and running; the one line on stderr is the
offscreen platform plugin's own, not NetLab's, and nothing was written to stdout.

**A silence with no control proves nothing**, so the negative control:

```
$ QT_QPA_PLATFORM=offscreen ./ui/app/frame/netlab-studio /home/user/.cache/buildtmp/not-a-model.txt
netlab-studio: /home/user/.cache/buildtmp/not-a-model.txt could not be opened: not an .nlm file (missing identifier)
exit=2
```

The same refusal, through the window's own `File > Open` rather than the command line, is asserted
in `test_robustness.cpp` ("a file that is not a model is refused by name"), including that the
message names the file and that the open document is untouched.

**And the hostile one**, re-run after the cost review's fixes (`nm` now counts 471 symbols). This
is the 2000-module, 4000-connection node model the review measured on, written as a real packed
`.nlm` by `test_review_cost.cpp` — `ui::Document::save_as` refuses an invalid model, so the fact
that it exists is also the statement that the product can carry it:

```
$ ls -l /home/user/.cache/buildtmp/netlab-ui-node-hostile.nlm
-rw-rw-r-- 1 user user 461852 ... netlab-ui-node-hostile.nlm
$ QT_QPA_PLATFORM=offscreen timeout 15 ./ui/app/frame/netlab-studio \
      /home/user/.cache/buildtmp/netlab-ui-node-hostile.nlm
This plugin does not support propagateSizeHints()
exit=124
```

Again exit 124 with the platform plugin's own line and nothing else: 451 KiB of node model opens,
lays out and paints with no diagnostic. The same open through `File > Open`, with every editor
rebuilt, is 386 ms in the development build and is asserted in `test_review_cost.cpp`.

## 9. What the adversarial review of this piece found

One lens, asked of every widget and every button: **does what the user SEES match what the
document HOLDS, and does what the editor SUBMITS mean what the user actually DID?** Six defects,
all six fixed on the review's branch, each with a test in `tests/test_fidelity.cpp` or
`sim/ui/core/tests/test_node_layout.cpp` that fails without the fix. Two of them are the same
defect in two editors, and that pair is the one to remember: **a combo box that keeps a value the
document does not hold is not a cosmetic problem, because a button submits what the combo box
says.**

1. **`Apply to field` retyped a field nobody had touched.** `refresh_field_panel` set the
   "Carries format" combo only *when the format was found* (`if (ref_row >= 0)`), so a field
   carrying a format the document does not have left the combo on whatever the previous field
   carried. The combo then read `eth_frame` for a field the document says carries `gone`, and one
   press of `Apply to field` — the gesture that means "change nothing" — submitted
   `SetFieldType(..., "eth_frame")` and pointed the field at a different format for real, with an
   undo entry. Fixed by setting the combo unconditionally (`findText` gives -1, which shows
   nothing), by saying in the field's caption which format is missing, and by refusing the Apply
   with that name in the message instead of submitting an empty one.
2. **The same shape in the node editor**, one step less harmful: `process_box_` used
   `std::max(0, at)`, so a module running a process model the document has lost read as
   `(none)` — a different document from the one on disk, and one the editor itself contradicts
   the moment `why_kind_refused` quotes the missing name back at the user. Fixed the same way,
   with the module caption saying what is missing. No edit could be submitted from it (`updating_`
   covers every refresh), which is why it is a lie and not a wrong edit.
3. **An enum module attribute could be typed into a value the file cannot carry.**
   `model::check_value` sends an `Enum` through `check_name`, so an empty symbol, one over 256
   bytes, or one carrying a control character leaves the document **unsaveable** — and a module's
   attributes have no schema, so this editor's own list is the only thing between the keyboard and
   the document. This is the `nan` defect of `sim/docs/ui-frame.md` 4 in a new place, and it was
   reachable from a document the validator accepts: a valid `.nlm` with one enum module attribute
   plus one keystroke. Three tests, one per way of breaking it. 4.6 has the rule.
4. **The ruler contradicted the boxes under it.** `layout_of_packet_format` took the format's
   total from `format_width` and each field's width from `format_widths`, which are two walks
   that seed one memo in two different orders — and inside a cycle the order decides which member
   of the cycle accumulates the other's bits. Fixed in `sim/ui/core`: a format that reaches a
   cycle reports no width at all, which is the only order-independent answer and is what the
   editor already says in words, and the ruler now comes out of the same pass as the boxes.
   Section 6 has the arithmetic, and the fix made the 1000-chained-format layout 2.1× cheaper by
   deleting a walk (7.2).
5. **and 6. Two objects of one name, where a command can reach only the first.** A document the
   validator refuses can carry two fields called `dup` or two connections called `mac_tx`. Both
   editors address them by name, so a click on the second selected the first — which both views
   then highlight, so the view is at least self-consistent — and `Move up` / `Disconnect` edited
   the first. The user's gesture did not mean what they did: `Disconnect` on the duplicate row
   removed the ORIGINAL wire and left the duplicate, and the status line said "Disconnected
   mac_tx", which is true of either. Both editors now say that the name is not unique and which
   one they can act on. The delete still happens, deliberately: refusing it would leave a
   document that cannot be saved with no way out of this editor. Reaching the second one needs
   position-addressed commands in `sim/ui/core` — section 11 item 11.

**Where the review looked hard and found nothing**, which is worth as much as the list above:

- **Every gesture's undo.** All eighteen gestures the two editors offer — including the two
  reorder drags, in both directions, and the deletes from the middle of a list — are exactly ONE
  undo entry whose revert restores the whole model, compared with `model::Model::operator==`,
  which compares `modules`, `connections` and `fields` in the order they stand in. Seven gestures
  that change nothing (a click, a drag that ends in the box it started in, a drag that lands on
  nothing, a field dragged back to where it started, a field dragged down and back, `Apply` with
  nothing changed, the same kind chosen again) leave no undo entry at all. Two cases in
  `test_fidelity.cpp`; nothing had to be fixed for either.
- **An edit submitted from inside `document_changed`.** Every handler that submits begins with
  `if (updating_) return;` or is a `QAction::triggered` a refresh cannot raise, and the
  `updating_` flag is saved and restored rather than set and cleared, so a nested refresh cannot
  switch it off early. No path was found from a refresh to a `submit`.
- **A widget destroyed inside its own signal.** Nothing in this directory deletes a widget.
  `fill_combo`'s `clear()` is never reached from the combo's own `currentIndexChanged`, and the
  two tables hold items and no cell widgets at all.
- **The on-disk encoding.** The geometry decision (section 3) took option (a), so nothing under
  `sim/modules/model` was touched, `kFormatMinor` did not move, and the "is a file written by the
  old encoding still read" question has no content for this piece. The round trip is still
  checked: one test writes the fixture as a real `.nlm`, reopens it through `File > Open` and
  asserts the module and field order the computed layout is keyed on.
- **The refusal paths.** Every refused edit in both editors puts its widget back from the model
  (`refresh_module_panel`, `refresh_attributes`, `refresh_field_panel`) and reports from the
  return value, which is what the host requires because it announces nothing when it refuses.
  There is no check box anywhere in this directory, which is the widget that would have shown an
  edit before the command was asked.

Two things the review deliberately did **not** change:

- `ui::SetAttr`, `ui::SetModuleAttr` and `ui::MoveNode` do not validate the VALUE they are given,
  so a command can make a document unsaveable. That is this project's standing decision and not a
  defect here: `sim/ui/app/frame/tests/test_frame.cpp` and the canvas's tests assert that
  `MoveNode` with a NaN coordinate returns `Ok`, because a document is allowed to be invalid while
  it is being built and the validator's complaint is a label in the status area. The rule that
  keeps a document saveable therefore lives in the VIEW, which is where defect 3 was fixed.
- `ui::ReorderField::apply` returns `Ok` for `from == to` and so leaves an undo entry that does
  nothing. No gesture can reach it — `FieldStack` emits no signal for a drag that changes nothing
  and `on_move` is bounded by the ends — but `NothingToDo` is what `command.hpp` says that state
  should be. It is pre-existing, in `sim/ui/core`, and shared with whatever edits a packet format
  next.

## 10. Clean room

Nothing of the commercial product is in this directory. No file of it was read while this was
written; what was used is this repository's own `sim/docs/spec-ui.md` 4.2 and 4.4, which state in
our own words what a node editor and a packet format editor are, and the headers in
`sim/ui/core`. No symbol of the reference product's API appears here, and the band order is
derived from our specification's sentence plus the engine's own `is_source`/`is_sink` rule, not
from anybody's layout file.

## 11. What is NOT done

1. ~~**A user cannot arrange the diagram.**~~ **Done, 2026-12-17**, as section 3 now describes —
   and as option (b1), a field of the module record, not the `Model::extensions` side-car this item
   expected, which is why no command that moves a module's name had to learn about geometry. What
   is still not done is a *packet field* position: there is none, and a field's index remains its
   position.
2. **Wires are two straight segments, not routed.** A wire between non-adjacent bands can pass
   over a box in the band between; it is painted under the boxes and the box wins the click
   (section 3, and a test). Orthogonal routing with obstacle avoidance is a wave of its own.
3. **A connection cannot be renamed** and a node model, process model, link model or packet
   format cannot be **created, renamed or deleted** from here: there is no command in
   `sim/ui/core` for any of it (`ui::Palette`'s `ImportNodeModel` is the only way a node model
   enters a document today, from the canvas). Each is a command plus its tests. This is the
   largest gap: a user can edit every node model and packet format the document already has, and
   cannot make a new one.
4. **A packet field cannot be renamed and has no default value editor.** `model::PacketField`
   carries `default_value`/`has_default` and nothing here reads or writes them; `SetFieldType`
   drops a default that belonged to the old type, which the editor does not mention.
5. **A node model's own attribute interface** (`NodeModel::attributes`, the `AttrDef` list that
   makes a node model a type) is not editable here. That is the schema the frame's inspector
   shows for a NODE, so editing it is a bigger decision than this piece: it changes what every
   instance in the document is allowed to assign.
6. **The shared inspector still shows nothing for a module.** The selection is reported
   correctly; the frame's sheet has no module case, because a module's attributes have no schema
   to build rows from (4.6). Giving modules a schema means giving a process model's `attributes`
   a defined relationship to a module's `attrs`, which is a model-format question and not a
   widget one.
7. **The per-notification cost is linear in the size of the library**, not flat: the shape check
   that stops a combo box being rebuilt is a string comparison per entry. A flat cost needs an
   edit counter or a version stamp on `ui::Document`, which is a change in `sim/ui/core` that
   every editor would benefit from and none of them has asked for yet.
8. **No band captions in a zoomed-out diagram, and no minimap.** The captions are drawn in the
   layout's left margin at the current zoom and become unreadable below about 40 %.
9. **The connection form does not pre-fill a free output index.** A user who drags a second wire
   out of a module that already streams from output 0 is told the index is in use rather than
   being offered the next free one.
10. **Only the four scalar value kinds can be ADDED as a module attribute**, and only five of the
    seven can be edited at all. The "New attribute" form offers boolean, integer, number and
    text; an `Enum` already in a document can be retyped in place (4.6, and the symbol has to be
    a name the file format can carry), and a list or a compound is shown read-only.
11. **A second object of one name cannot be reached at all.** Every by-name command in
    `sim/ui/core` — `DeleteField`, `SetFieldType`, `SetFieldWidth`, `Disconnect`, `DeleteModule`,
    `RenameModule`, `SetModuleAttr` — finds the FIRST object that answers to the name, so in a
    document that carries two fields called `dup`, or two connections called `mac_tx`, the second
    one can be seen, selected (the selection moves to the first, which is what will be edited)
    and never edited. Both editors now SAY so rather than letting a button act on an object the
    user was not pointing at (section 9), which is the whole of the fix available here: making
    the second reachable means a position-addressed form of each of those commands, in
    `sim/ui/core`, with an apply → revert → whole-model compare test each. `model::validate`
    refuses such a document and `ui::Document` holds it, which is why it is a gap and not a
    non-question.
12. **A notification still allocates a `std::string` per object of the layout.** 110 ms of a
    146 ms notification on a node model of 2000 modules and 4000 connections is
    `layout_of_node_model` building 6000 strings — the box names, the wire names and the wire
    labels — plus two `std::map`s keyed on the lane. The cost is linear and it is the largest
    single thing left (7.4). Removing it means `ui::ModuleBox` and `ui::WireRoute` holding
    `std::string_view`s into the model, or an index rather than a name, which changes a public
    struct of `sim/ui/core` and the lifetime rule that goes with it ("hold names, never indices"),
    so it is a decision and not a tidy-up. A cheaper half-measure that is also open: skip
    `diagram_->rebuild()` and the connection table's refill on a notification that did not touch
    this node model, which needs a comparison of the node model against a cached copy or a
    version stamp on `ui::Document` — the same stamp item 7 asks for.
13. **Neither editor has a keyboard shortcut**, which is why no key reaches anything it should
    not (7.4). Giving `Delete module` or `Disconnect` the obvious `QKeySequence::Delete` would put
    a THIRD action with that shortcut in the window — `canvas.delete` and `outline.delete` both
    already have it — and Qt resolves an ambiguous shortcut by firing none of them. Shortcuts for
    this piece therefore wait on the frame giving an editor's actions a
    `Qt::WidgetWithChildrenShortcut` context, or on the frame removing a non-current editor's
    actions rather than only hiding its menu. That is a frame decision; it is recorded here
    because this editor is the one that notices.
14. **`Zoom to fit` clamps at 1:8 and now says so, but there is no way to get to a module by
    name.** On a node model a generator wrote, "scroll to see the rest of the 2000 modules" is
    true and not much help. A `Find module` that scrolls the diagram to a name — the view already
    has `pixel_of_module` — is the missing half and is a few lines in this directory.
