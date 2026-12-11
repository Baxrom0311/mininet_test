# The project canvas

Status: built and tested, 2026-12-11, branch `sim/ui-canvas`. Directory `sim/ui/app/canvas`,
library `netlab_ui_canvas`, class `netlab::ui::canvas::CanvasEditor`, tests
`netlab_ui_canvas_tests` (headless, `QT_QPA_PLATFORM=offscreen`, `-DNETLAB_BUILD_UI=ON`).

This is the editor a user spends their time in: the network as icons and wires on a scrollable,
zoomable sheet, one scope at a time. It is written against `sim/docs/ui-frame.md` sections 1 to 3,
uses the queries and commands of `sim/docs/ui-core.md`, and adds no geometry and no model rules of
its own. `sim/docs/spec-ui.md` section 4.1 is what it is for.

## 1. What it owns, and what it does not

| the canvas owns | somebody else owns |
|---|---|
| one scope at a time, by name, and the way in and out of subnets | the document, the file, the undo history: the frame |
| the zoom, the pan, and the pointer | what an edit DOES: a `ui::Command` in `sim/ui/core` |
| what is selected on the sheet | the property sheet: the frame's attribute inspector |
| the palette, the libraries the user has opened, and the import a placement needs | what a palette prefers when two libraries clash: `ui::Palette` |
| which command a gesture becomes, and the names new objects get | where anything is drawn: `ui::layout_of_scope` and friends |

Two classes, and the split is worth stating because it is not the obvious one:

- **`CanvasView`** (`canvas_view.hpp`) is a `QAbstractScrollArea`. It owns the *sheet*: the scope,
  the scale, the scroll bars, the selection, the gesture in progress. It submits exactly one kind
  of command, the move of a drag, because only it knows where a gesture begins and ends.
- **`CanvasEditor`** (`canvas_editor.hpp`) is the `frame::Editor`. It owns everything about the
  *document* that the frame does not: the palette and its libraries, the placement and delete
  commands, the breadcrumb, the actions in the menu bar, and the one line of text that tells the
  user what just happened.

An editor's whole access to the document is `DocumentHost`, and that is not relaxed here: there is
no non-const `model::Model` anywhere in this directory, and every change is a command from
`sim/ui/core`.

## 2. The interaction model

**Selecting.** A click selects what is under the pointer; shift-click adds or removes; a drag that
starts on empty space is a rubber band (shift keeps what was selected); `Select all` and `Select
nothing` are actions with the usual key. The band takes a node or subnet whose position is inside
it and a link only when **both** of its drawn ends are - `ui::objects_in`'s rule, which makes a
band select a sub-network rather than every wire that happens to cross it.

**What reaches the inspector.** The canvas keeps a `ui::Selection`, which is a set. The frame's
inspector asks one question - which single object is selected - so `report_selection` carries
`Selection::single()`: the one object when exactly one is selected, and nothing when none or
several are. Every change to the set goes through it, so the sheet and the property sheet never
disagree.

**Scope.** Double-click a subnet icon to descend, or select it and use `Open subnet`. `Up one
level` and the breadcrumb go back; the breadcrumb's first button is always the top level. The
scope is held as a **name** and looked up again after every edit; a scope whose subnet is no
longer in the document falls back to the top level, and a selection does not travel between
sheets.

**Placing.** Pick an entry in the palette and the next click places it. A node model places a node
at the click, in the current scope; a link model takes two clicks, naming the two nodes the link
joins. `Escape` puts the tool away. A link's ends must be nodes - `Link::a` and `Link::b` are node
names - so clicking a subnet icon says to open the subnet and pick one inside it rather than
quietly doing nothing.

**Placing from a library** is an import. `ui::collect_node_model` gathers the node model with the
process models and packet formats it refers to, and `ui::ImportNodeModel` puts what the document
lacks into it, so what is saved is a document that stands on its own. That is a separate undo
entry from the placement (section 9, item 2).

**Dragging** a node or a subnet icon moves it. The whole gesture is **one** undo entry: the first
move goes through `submit`, every later one through `submit_coalescing`, which reaches
`Document::run_coalescing` and `MoveNode::absorb`. One undo goes back to where the drag started,
not to where the pointer was one event ago.

**Deleting** takes the selected nodes and links, links first (section 3.6).

**Zoom and pan.** Scroll bars, middle-button drag, and control with the wheel to zoom about the
pointer; `Zoom in`, `Zoom out`, `1:1` and `Zoom to fit` are actions. The zoom is clamped to
1/32 .. 16.

## 3. The decisions that could have gone another way

### 3.1 No `QGraphicsScene`, which the specification suggests

`spec-ui.md` 4.1 says "Rendering is `QGraphicsView` with one item per object". This is one widget
that paints the scope directly in `paintEvent`, and the reason is in the sentence right after that
one in the specification: *selection and hit-testing live in `ui::core` as geometry over the
model, not in the scene graph.*

A `QGraphicsItem` has a position and a shape. One item per object is therefore a **second copy of
the model's geometry**, which has to be rebuilt or patched after every command, which is the thing
most likely to go quietly wrong: an item left at the old position after an undo looks exactly like
a bug in the undo. It also brings a second hit test (`QGraphicsScene::items`) that would have to be
kept agreeing with `ui::hit_test`, and the first time they disagreed about a link that crosses into
a subnet, the one in `ui::core` would be the tested one and the one on screen would be the other.

What the scene graph buys is item-level culling through a BSP tree. Here culling is a rectangle
test over a vector the canvas already holds, and the measurement in section 8 says what that
costs: 6 ms to paint six thousand objects, 0.7 ms when zoomed in so that most of them are off
screen. That is not a reason to keep a second model.

What this costs instead: no per-item caching, no built-in item transforms, and a repaint is the
whole viewport. If a future need (hover highlighting at 60 Hz over a hundred thousand objects)
makes that too expensive, the answer is a kept `ScopeIndex` and a dirty rectangle, not a scene.

### 3.2 Icons are a fixed number of PIXELS; positions are model units

`ui::HitParams` is in model units and a zoomed view divides by the scale, so a target is a constant
number of pixels. If the icon were drawn at a fixed size in **model** units, the drawn circle and
the hit circle would agree at 1:1 and nowhere else: at 4x the icon would be 96 pixels across and
the click target 24. So the icon is 24 pixels (a node) or 32 (a subnet), at every zoom, which is
exactly `2 x node_radius` and `2 x subnet_radius`, and the thing the user aims at is the thing the
hit test measures. `test_canvas_gestures.cpp` pins it: eleven pixels from the centre hits and
twenty misses, at 1:1 and at 4x.

The SIZE was not enough, and the fidelity review found it: the SHAPE has to match too. A node is
drawn as a circle and was measured as one, but a subnet is drawn as a BOX and was also measured as
a circle - its inscribed one - so the four corners of the icon were drawn and dead. A click
fourteen pixels out along both axes is inside the box, inside its inner outline even, and 19.8
away in a straight line, so it selected nothing. The fix is in `sim/ui/core`, where the geometry
belongs: `hit_test_all` measures a subnet as a square of half-extent `subnet_radius`, which is
what `paint_objects` draws, and `HitParams` now says what shape each number describes.
`tests/test_selection.cpp` has the corner case and `test_canvas_review_fidelity.cpp` the click at
1:1 and at 4x. The rule to keep: the hit test measures the shape that is DRAWN, and a view that
draws an object some other way has to say so in `ui::core` rather than quietly disagree with it.

The cost is that zooming out does not make the icons smaller, so a dense project stays dense. A
real modelling tool eventually wants a level-of-detail rule (dots past some zoom); this has one
only for labels, which are left out below half scale.

### 3.3 `position_of` was fixed in `sim/ui/core` rather than avoided here

`sim/docs/ui-core.md` item 11 recorded the trap: `position_of` for a link was scope-free and
reported the midpoint between its two **nodes**, while the hit test used the scope-aware endpoints.
On this project's own sample that is 70 units from the line the user can see and click.

**It is fixed, not avoided.** `position_of` now takes the scope, and it is the only answer: a node
or subnet that is not drawn in that scope has no position in it, and a link's position is the
midpoint of the two objects it is **drawn between**. The old signature is gone, so no later editor
can call the wrong one. `tests/test_selection.cpp` has the case that used to be wrong, and asserts
the stronger thing as well: a click at the reported position hits the link.

Beside it, `layout_of_scope` answers the whole scope in one pass - the same objects
`objects_of_scope` reports, in the same order, each with where it is drawn and, for a link, its two
drawn ends. That exists because the canvas needs all of it at once: six thousand calls to
`position_of` would search the model's lists six thousand times, which is the nodes-times-links
shape that `ui-core.md` section 9 took out of the hit test.

### 3.4 A click is not an edit, twice over

`ui-core.md` item 13: nothing refused a command that changed nothing, so a plain click of a node
produced a `MoveNode` to the position it already held, joined the undo stack and marked the
document modified. The review that found it left the fix to whoever owned the app layer. Both ends
are now closed:

- **In `sim/ui/core`**, `EditError::NothingToDo`, with `MoveNode` and `MoveSubnet` returning it
  when the object is already there. It is an error value rather than a successful no-op because
  of what `Ok` costs: an undo entry, a discarded redo branch, a modified flag and a revalidation.
  The other no-ops `ui-core.md` names (`SetAttr` to the value it holds, `ReorderField` /
  `ReorderTransition` with `from == to`) are **not** changed - they belong to editors that do not
  exist yet, and their authors now have the value to return.
- **In the canvas**, a gesture does not begin until the pointer has moved more than three pixels,
  so a hand that trembles between pressing and releasing produces no command at all. The threshold
  is the belt and `NothingToDo` is the braces; the cost of getting this wrong is a document that
  claims unsaved changes because somebody clicked something.

What is NOT fixed: a deliberate drag that goes somewhere and comes back leaves one undo entry whose
revert changes nothing. That is a gesture the user really made, and taking it off the stack would
mean a command that can retract itself after being accepted.

### 3.5 `DocumentHost` grew one function

A drag has to be one undo entry, `Document::run_coalescing` is how, and `DocumentHost` had no way
to reach it: `submit` goes to `Document::run`. The addition is
`DocumentHost::submit_coalescing`, **defaulting to `submit`**, with `FrameHost` overriding it.

It is not a back door. It submits a `ui::Command` through the document exactly as `submit` does;
what differs is one line of history keeping. The decision it carries - where a gesture begins - is
the one piece of the undo history that only a view can know, which is the argument
`sim/ui/core`'s own header makes for `run_coalescing` being a separate entry point in the first
place. The default means every host written before it still compiles and still works, and
`test_canvas_robustness.cpp` drives the canvas through a host that does not override it: the drag
is then many undo entries, which is worse and not wrong.

### 3.6 A delete is one command per object, and a subnet is not deleted at all

`sim/ui/core` has no command that deletes a set, so deleting three objects is three undo entries;
the status line says so rather than leaving the user to discover it at the third undo. Links go
first, because `DeleteNode` takes the links that end on the node with it and a node deleted first
would leave an explicitly selected link already gone.

The line counts the links the **document** lost, not the ones that were asked for by name, which
is not the same number and was the second thing the fidelity review found: a node takes its links
with it, so deleting `b` removed `a_b` and `b_c` - both drawn on that sheet, both watched to
vanish - while the line said "0 link(s)". The count has to come from the model, because `submit`
takes ownership of the command and `DeleteNode::links_removed()` cannot be read afterwards, so
the handler takes `model().links.size()` before and after and says how many of the difference
went along with a node. The undo-step count stays the number of commands: a link a node took with
it is part of that node's one entry and is not a step of its own.

There is **no `DeleteSubnet`** (`ui-core.md` item 8.1): what happens to what is inside a deleted
subnet - go with it, or move up a level - is a product decision, not a mechanical one, and this
editor does not make it on its own. A selected subnet is reported as "a subnet cannot be deleted
yet" and left alone.

### 3.7 A drag moves one object

`MoveNode::absorb` merges moves of the same node, so a drag of a selection of five would be five
undo entries per mouse event. `ui-core.md` item 10 names the missing piece: a command that moves a
set. Until it exists, a drag moves the object under the pointer and the status line says so. The
alternative - refusing to drag while several things are selected - is worse for the common case of
grabbing something that happens to be in a band.

### 3.8 The scroll bars span the content box **unioned with what the viewport is looking at**

This is the subtlest thing in the directory and it is a correctness problem, not a cosmetic one.
The box is derived from the objects' own coordinates, so dragging the leftmost node to the right
shrinks it on the left. A scroll bar whose range has shrunk clamps its value; a clamped value moves
the origin; a moved origin moves which model point is under the pointer - while the pointer is
holding a node. The node runs away from the hand. Keeping the rectangle currently on screen inside
the box means the origin is always representable and never has to be clamped.

The visible consequence is that panning and zooming grow the sheet for as long as the user keeps
looking around; `Zoom to fit` recomputes it from the objects alone, and so does changing scope.

Keeping the view is right only while it is the SAME sheet, which the fidelity review found was
not checked: `rebuild` can ALSO discover that the scope's subnet has gone and fall back to the
top level, and the origin it then restored was a position on a sheet that no longer exists. A
user whose subnet was deleted from another view landed on whatever part of the top level happens
to share those coordinates, which for a subnet placed a long way out is blank space with
everything off to one side. A fallback now lands where `set_scope` lands - at the corner of the
content - and only a rebuild that stayed on its sheet keeps the view.

### 3.9 A broken document is drawn, and `Up` always gets out

`ui-frame.md` 2 says a document is allowed to be invalid while it is being built, and `ui-core.md`
9.3 is a list of the shapes one can take. A canvas repaints between any two commands, so each of
these is a case in `test_canvas_robustness.cpp`:

- a coordinate that is **not finite** is left out of the bounding box rather than turning it into
  a NaN, and every pixel is clamped before it is ever cast to an `int` - `static_cast<int>` of an
  infinity is undefined behaviour, which under this build's UBSan is a failed test and in a
  shipped one is anybody's guess.
- a coordinate that is **finite but a very long way out** is left out of the bounding box too, and
  this one is the worse case of the two because the document is **valid**: `model::validate` asks
  a coordinate to be finite and nothing else, so one node at 1e300 is a model the status area calls
  valid. The box the scroll bars span used to be the min and max of the objects' own coordinates
  and `origin()` is `content_.x0` plus a bounded scroll offset, so that one node put the origin at
  -1e300, every other object's pixel at about 1e300, and **nothing on the sheet could be clicked,
  dragged or deleted any more** - a unit mix-up was enough to kill the editor on a document
  nothing was complaining about. The limit is `kCoordLimit`, which is `kPixelLimit`: the longest
  scroll bar this view can have, so a box wider than that could not be scrolled across at 1:1
  even if it were kept. The far object is still in the layout, still in `Select all` and still
  deletable; it is simply not somewhere a pointer can go, which is the truth about it. The box is
  clamped to the same limit as a second line of defence, and `Zoom to fit` fits what can be
  reached rather than zooming all the way out to include what cannot. Found by the fidelity
  review; `test_canvas_review_fidelity.cpp` has it, and against the code before the fix five of
  its assertions fail, two of them "another object is still clickable".
- a coordinate out past that limit is also **clamped and then culled** rather than drawn: the
  draw clamp is 40000 pixels, three orders of magnitude outside any window, so `paint_objects`'s
  viewport test throws the icon away. The clamp is there so that the cast to `int` is defined,
  not so that the icon appears at the edge.
- the grid's **line count** is bounded as well as its loop condition: `x += 10` does not move `x`
  at all when `x` is 1e300, so the condition alone never ends.
- a **parent chain that is a cycle** shows no step twice (the walk stops at a subnet it has already
  been through, and the subnet count is the backstop), and `Up` goes **straight to the top** when
  the chain does not reach it. Stepping to the parent instead would walk round the cycle for as
  long as the user kept pressing. The frame's outline had to be fixed twice for this shape.
- a **link to a node that is not there** is simply not drawn - one of its ends is not an object of
  any scope - and the rest of the sheet is.
- the breadcrumb is **bounded at 16 steps** whatever the nesting is, the deepest being the ones
  shown, behind one button that goes to the top. Nothing in the format limits subnet depth.

### 3.10 The validator's complaint is drawn on the object

`ui-frame.md` "not done" item 6 asked for this: the frame turns `model::Error::path` into an object
with `frame::object_at_path`, and the canvas rings that object with a dashed marker when it is on
the current sheet. There is no second resolver here and no dialog anywhere - the frame's status
area says it in words at the same time.

### 3.11 Breadcrumb buttons are reused, never rebuilt

A breadcrumb that destroyed its buttons on every scope change would be deleting the button whose
`clicked` is still being emitted - the click is what changed the scope. `deleteLater` only moves
that to the next trip round the event loop and leaves the old buttons as children until then. The
buttons are a pool; the scope each one goes to is a property read when it is clicked.

## 4. Painting

`QPalette` roles, not fixed colours: `Base` for the sheet, `Text` for ink and for the grid at low
alpha, `Button` for an icon's fill, `Highlight` for a selection and the band. The one fixed colour
in the directory is the dashed ring on the object the validator is complaining about. There are no
image files: no icon is loaded, drawn from, or shipped.

A node is a circle, a subnet a rounded box with a second outline inside it - it stands for a whole
network, so it is drawn as a container. Links are painted first so that icons sit on top of them.
Labels are drawn beside an icon and left out below half scale, where they would be unreadable and
there could be thousands of them. The grid's step is the decade of model units whose pixel step
lands between 8 and 80, so it is a usable reference at every zoom and never a solid fill.

## 5. The frame's contract, kept

- **Names, never indices or pointers.** The scope, the selection, the object being dragged, the
  first end of a link being drawn and the palette entry in hand are all names, re-looked-up after
  every change, and every one of them is willing to find nothing: the drag ends quietly if what it
  is holding is deleted from another view, the selection drops what the model no longer holds
  (`ui::Selection::prune`) and what this scope no longer draws, the half-drawn link drops its
  first end and says so, and the scope falls back to the top level.
  The half-drawn link's end was the one the fidelity review found missing. It was held across
  every edit, so a delete or an undo of the node it named left the gesture live with nothing to
  draw its preview from, and the user's next click - which they meant as "start a link here" -
  became a doomed second end and an `AddLink` refused for an object they had never named. The
  rule now matches the selection's: a name that is no longer DRAWN on this sheet is dropped.
- **No command is submitted from `document_changed`,** in any branch.
- **The editor never touches the history.** `Escape` abandons a gesture where it stands; taking the
  moves back is `Edit > Undo`.
- **One dialog, and only from a button the user pressed**: `Open library...`. A test calls
  `CanvasEditor::open_library(path)` instead, exactly as the frame's tests answer its choosers.
  Nothing on an automatic path can raise a modal dialog.
- `sim/ui/app/CMakeLists.txt` was not edited: it globs this directory.

## 6. What was added to `sim/ui/core`

With tests, in the same commit, and all of it Qt-free:

| addition | why it is there and not in the widget |
|---|---|
| `position_of(model, scope, ref)` - a **changed signature** | section 3.3. The scope-free version was a trap; it is gone rather than deprecated |
| `ScopeItem` and `layout_of_scope(model, scope)` | the whole scope's drawing geometry in one pass, so a repaint is not nodes-times-links |
| `MoveSubnet` | a subnet carries `x` and `y` exactly as a node does and the canvas draws it as an icon the user drags; nothing could move one |
| `EditError::NothingToDo`, returned by `MoveNode` and `MoveSubnet` | section 3.4 |
| a subnet's hit area is the **square** it is drawn as, not its inscribed circle | section 3.2. A view may not carry a second hit test, so the shape a view draws is a fact this layer has to hold |

`tests/test_selection.cpp`, `tests/test_commands.cpp` and `tests/test_hostile.cpp` carry the cases;
`netlab_ui_core_tests` is 129 cases / 6778 assertions after them, up from 125 / 6658 (128 / 6770
before the subnet-shape case the fidelity review added).

One function was added to the frame: `DocumentHost::submit_coalescing` (section 3.5), with
`Editor::submit_coalescing` beside `Editor::submit`.

## 7. Tests

`netlab_ui_canvas_tests`, Catch2 with its own `main()` (a `QApplication` has to exist before the
first widget), `QT_QPA_PLATFORM=offscreen`. **37 test cases, 958 assertions**, measured by running
the binary at this revision - 25 cases and 617 assertions when this section was written, the rest
added by the fidelity review that followed.

Gestures are **real Qt events** - `QMouseEvent`, `QWheelEvent`, `QKeyEvent` sent to the view's
viewport through `QApplication::sendEvent`, which is where a `QAbstractScrollArea` receives them.
Calling the handlers directly would test the handlers and skip the thing most likely to be wrong,
which is the pixel the event carries.

- `test_canvas.cpp` - what is drawn in each scope and that it is exactly `objects_of_scope`'s
  answer; a link drawn to a subnet icon, with a click at the reported midpoint hitting it;
  descending and coming back, by double click, by action and by breadcrumb; a selection reaching
  the frame's inspector, and two selections letting it go; placing a node (the right model, the
  right scope, the clicked coordinate, the undo text, the name of the second one); placing from a
  library (the node model AND the process model it runs land in the document, the document stays
  valid, undo takes both back, a second placement does not import twice, a file that is not a
  model is refused); drawing a link, and the three things that are not an endpoint; deleting, with
  the links a node takes with it and a model that compares **equal** after the undo; a new subnet
  and a subnet inside it; and the palette's shadowing rule, with the shadowed row present but not
  selectable.
- `test_canvas_gestures.cpp` - a click selects and **is not an edit**, fifty times over; a hand
  that trembles is still a click; shift-click; the band, including both-ends-or-no-link and a band
  drawn up and to the left; a twelve-event drag that is ONE undo entry and undoes to exactly the
  model it started from; the pointer keeping hold of the node for the whole gesture (3.8); two
  drags being two edits; a drag of a subnet icon; the links following because they are drawn from
  the model; a multi-object selection dragging one object and saying so; `Escape`; the hit radius
  in pixels at two zooms; a control-wheel zoom keeping the point under the pointer; the zoom
  bounds; fit; and a middle-button pan - with "and nothing in there was an edit" after each.
- `test_canvas_robustness.cpp` - the shapes of section 3.9, each timed so that a hang fails rather
  than runs for ever; the scope and selection guards, driven through an eleven-line `DocumentHost`
  of the test's own, which is the only way to put the model into a state no command can produce; a
  document replaced by a different one **that uses the same names**; `File > New`; a library not
  following into the next document; a host that does not implement `submit_coalescing`; and the
  measurements.

- `test_canvas_review_fidelity.cpp` - what the adversarial fidelity review found, each case a
  failing test before the fix beside it: the corner of a subnet icon (3.2), the links a delete
  took with it (3.6), the half-drawn link's first end (section 5), an object out at 1e300 taking
  the whole sheet with it (3.9), a scope falling back to the top level and keeping the deleted
  sheet's origin (3.8), the elided breadcrumb's own count of what it is hiding, and `Place from
  palette` offered live for a tool it would not arm. Plus the places that review looked hard and
  found nothing, kept so that the next change has to keep them true: a subnet reaching the
  inspector as a subnet and not as a node of the same name; a library placement undoing to a
  model that compares **equal** to the one it started as, for a node model and for a link model;
  a NaN coordinate's icon being left out, its dashed ring having nowhere to go, and no click
  anywhere on a 900x600 grid finding it; a drag refused mid-gesture;
  and that 9.17's link-model clash cannot be reached through this editor at all, because
  `ui::Palette` shadows the library's entry and `Palette::find` answers the unshadowed one.

Two of those cases are there because they failed first: the breadcrumb accumulating buttons (3.11)
and `Up` walking round a cycle for ever (3.9) were both found by the test that now pins them.

**Non-vacuity, by mutation.** Each defence was broken on its own and the suite re-run:

| what was broken | what failed |
|---|---|
| the drag never coalesces (every move its own `submit`) | 3 cases, 7 assertions, in `netlab_ui_canvas_tests` |
| the 3-pixel drag threshold removed | 1 case, 2 assertions (the trembling hand) |
| `MoveNode` no longer answers `NothingToDo` | 1 case, 5 assertions, in `netlab_ui_core_tests` - and **nothing** in the canvas's |
| a subnet measured as a circle again | 13 assertions in 1 canvas case, 3 in 1 `netlab_ui_core_tests` case |
| the half-drawn link's end not dropped | 5 assertions, 1 canvas case |
| the delete line counting commands instead of links, and the breadcrumb's count off by one | 3 assertions, 2 canvas cases |
| the far-coordinate guard removed (both halves of it) | 5 assertions, 1 canvas case, two of them "another object is still clickable" |
| a scope fallback keeping the old sheet's origin | 4 assertions, 1 canvas case |
| `Place from palette` live for a current-but-unselected row | 1 assertion, 1 canvas case |

The last row is worth keeping rather than tidying away: with the threshold in place the canvas
never submits a zero-length move, so its own tests cannot tell whether the layer below refuses
one. The two defences of section 3.4 are tested where each of them lives, and neither test is
standing in for the other.

## 8. What was measured, and on which build

Two builds of the same tests, on the project server (32 cores, shared with other agents), both
GCC 15:

- **unoptimised with ASan and UBSan** - the development build, `-DNETLAB_BUILD_UI=ON`, which is
  what `ctest` runs;
- **optimised, no sanitizers** - `-DNETLAB_SANITIZE=OFF -DCMAKE_BUILD_TYPE=Release`, which is what
  an interface ships as.

A project of **2000 nodes and 4000 links in one scope**, 6000 objects drawn, the same model
`sim/docs/ui-core.md` section 9 measures. The test prints which build it is in, from
`__SANITIZE_ADDRESS__`, so a figure cannot be quoted without it.

| operation | ASan+UBSan | optimised |
|---|---|---|
| `layout_of_scope`, 6000 objects | 76.3 ms | **2.0 ms** |
| repaint, whole sheet | 10.8 ms | **6.1 ms** |
| repaint, zoomed 4x (most of it off screen) | 3.6 ms | 0.7 ms |
| a click, hit test included | 42.4 ms | **1.5 ms** |
| a drag, per mouse-move event, repaint not included | 82.6 ms | **2.6 ms** |

The ASan+UBSan column was **re-measured by the fidelity review** on the same machine after its
changes. The figures are not stable to the decimal, because the measurement shares the machine
with whatever else is building, so what is worth writing down is the spread over several runs
rather than one run's numbers: 76.4-79.9 / 10.6-13.8 / 3.5-3.9 / 42.0-43.0 / 85.0-88.8 ms, each
range containing or within a few per cent of the figure above it. The review therefore cost
nothing measurable, and the column reproduces. One run taken while the whole test suite was
running on four cores read 116 / 15.9 / 3.5 / 63.8 / 128.3, which is worth recording as the shape
of the noise: a loaded machine inflates these by half, so a figure measured here and a figure
measured on an idle machine are not comparable to better than that.
The optimised column was **not** re-measured - that needs the second build, and nothing in the
review's changes is on a path whose cost differs between the two.

A drag event costs the move plus the repaint it schedules: about **8.7 ms** optimised at this size,
which is 115 events a second, comfortably above a pointer's 60. Unoptimised it is 93 ms, so a drag
on a 2000-node project in the development build is visibly behind the pointer - which is worth
knowing before anyone reports it as a defect.

The repaint is the one figure that is mostly Qt's raster engine rather than this code, which is why
the two builds are only a factor of two apart there and a factor of thirty everywhere else.

`tests/test_canvas_robustness.cpp` also keeps a **shape** test that is not a benchmark, for the
same reason `ui-core.md` 9.1 does: a repaint of a scope of three objects in a document of six
thousand must cost less than a repaint of the six thousand (measured 2.9 ms against 10.6 ms). The
ratio is the assertion, because a threshold in milliseconds would fail on a busy afternoon and pass
at night, and a test that fails for a reason that is not in the code gets switched off.

Everything else that was run:

- `netlab_ui_canvas_tests`: 37 cases, 958 assertions, leak-free under LeakSanitizer (widgets are
  parented or on the stack). 20 consecutive runs, plus `--order rand` and `--order decl`: no
  failure, no flake.
- **Clang 21**, same options, separate build directory: all four UI targets build with **no
  warning**, and `netlab_ui_canvas_tests`, `netlab_ui_core_tests` and `netlab_ui_frame_tests` all
  pass there. Re-run after the fidelity review on Ubuntu clang 21.1.8: no warning, and
  958 / 6778 / 4509 assertions, all pass.
- `-DNETLAB_BUILD_UI=OFF` (the default), clean build directory, re-checked after the fidelity
  review because it changed `sim/ui/core`: configures with no mention of Qt in the log, `ui/app`
  is not added to the build at all, and `netlab_ui_core_tests` builds and passes there - 129
  cases, 6778 assertions.
- `netlab_ui_core_tests` after the changes of section 6: 128 cases, 6770 assertions, pass - and
  **129 cases, 6778 assertions** after the fidelity review's subnet-shape case, re-measured here.
- `netlab_ui_frame_tests` after `submit_coalescing`: 41 cases, 4509 assertions, pass - re-measured
  unchanged after the fidelity review, which touched nothing the frame reads.
- The whole tree, `-DNETLAB_BUILD_UI=ON`, GCC 15 with ASan and UBSan and
  `-Wall -Wextra -Wpedantic -Wshadow -Wconversion -Werror`: **35 of 35 suites pass**, no warning,
  1102 s wall with `ctest -j4` (the two Ethernet validation gates are 719 s and 1102 s of that and
  run in parallel with everything else). Re-run by the fidelity review from a clean build of its
  own branch: **100% tests passed, 0 tests failed out of 35**, 1399 s wall, the build itself with
  no warning, and the longest gate `netlab_validate_case_eth_coax_collisions` at 1239 s - so the
  changes to `sim/ui/core` cost the rest of the tree nothing, which is the point of re-running a
  whole tree for a change to one widget.
- The optimised build of all four UI targets: **no warning**.
- **The real executable, by hand**: `netlab-studio` now opens with the canvas as its first tab.
  A `.nlm` written by the model module's own writer (`demo`, 5 nodes, 3 links, two nested subnets)
  opens and renders: the top level shows two workstations, the wire between them, the campus icon,
  and the link from `wkst_2` to a node **inside** campus drawn to the campus icon - which is
  section 3.3 visible rather than argued. Descending shows `Top > campus > floor1` and that
  subnet's own three objects. It was rendered to a PNG twice (`QWidget::grab`, a throwaway program
  kept out of the repository) and looked at; one thing the first render showed was fixed by it -
  `Zoom to fit` reserved its margin in model units, so the campus label ran off the right edge, and
  the margin is now reserved in pixels, which is what labels are drawn in.
  The 2000-node project of the measurements above opens in it too, and the window stays up.
  The fidelity review rendered the sheet once more the same way, to settle 3.2 with a picture
  rather than an argument: the subnet's icon is a rounded box with an inner outline, 32 pixels
  across at 1:1, and its corners are ink - which is exactly the part of it the hit test used to
  miss. The nodes beside it are circles. `netlab-studio --version` still prints `NetLab 0.1` and
  exits 0.

## 9. What is NOT done

1. **No background.** `spec-ui.md` 4.1 asks for a chosen background: none, a grid, a geographic map
   or an image. There is a grid and nothing else. A map needs projection and tiles, and an image
   needs a place in the document to say which image - which is a format question.
2. **An import and a placement are two undo entries.** Placing from a library submits
   `ImportNodeModel` and then `AddNode`, so undoing once leaves the definition behind. One entry
   would need a command that composes two, which belongs in `sim/ui/core`.
3. **A refused import cannot name what clashed.** `ImportNodeModel::conflict()` says which
   definition differs, and a refused command is destroyed inside the document - `submit` returns an
   `EditError` and nothing else. The message says that one of the models differs without naming it.
   Naming it needs the frame to hand the command back on refusal.
4. **No multi-object move, no clipboard, no align, no distribute, no grouping** (`ui-core.md` 10).
   A drag moves one object; copy and paste need a command that adds a set.
5. **No `DeleteSubnet`,** so a subnet can be created and never removed (section 3.6). This is the
   gap a user meets first.
6. **A node cannot be dragged into a subnet.** `ui::Reparent` exists and would do it; the gesture -
   drop a node on a subnet icon and have it change scope - is not written, and it needs a decision
   about what the node's coordinates become on the other sheet.
7. **A link cannot be re-attached.** `ui-core.md` 8.6: there is no `SetLinkEndpoints`, so moving an
   end is a delete and an add.
8. **Nothing names a link's ports.** `Link::a_module` and `b_module` exist in the format and the
   node editor is where they belong; a link drawn here leaves them empty, which is valid.
9. **A link's drawing does not depend on its kind.** A bus link is drawn exactly like a
   point-to-point one, which for a bus - placed once and tapped by many nodes - is wrong on its
   face. The palette groups them correctly; the sheet does not yet draw them differently.
10. **No hover feedback, no tooltips, no context menu, no rotation, no icon images,** and the
    cursor never changes shape. The hit test is fast enough for hover (section 8); the drawing
    decisions are not made.
11. **Labels can overlap** when nodes are close, and nothing moves them out of the way.
12. **A whole-viewport repaint per edit.** There is no dirty rectangle and the layout is rebuilt
    from scratch on every `Edited`. Section 8 says what that costs; the next step if it ever
    matters is a `ScopeIndex` the canvas keeps and an incremental update for `MoveNode`, which
    needs the command to be able to say what it changed.
13. **Undo does not restore the view.** Undoing a drag moves the node back but does not scroll to
    it, so an undo of something off screen is invisible. The frame owns the history and an editor
    is not told which object an undo touched.
14. **The canvas has never been used, only rendered.** Everything ran under `offscreen`. What is
    known from the three renders is in section 8; what is not known is anything about how it
    feels - whether the 3-pixel drag threshold is right, whether 1.25 per zoom step is right, and
    whether the icons are the right size on a real display.
18. **A node whose coordinate is not finite cannot be repaired from this editor.** It is in the
    layout and in `Select all`, but `paint_objects` leaves it out (there is no pixel for a NaN),
    the validator's dashed ring of 3.10 has nowhere to go, and no click anywhere finds it - so
    the only gestures that reach it are `Select all` and then `Delete`. A coordinate is not an
    attribute, so the frame's inspector does not offer it either (`ui-frame.md` "not done" 4),
    and `Edit > Undo` is the repair. The canvas does not CAUSE this - every gesture here checks
    its arithmetic before it submits - but it is the one shape of invalid document it cannot help
    with, and `test_canvas_review_fidelity.cpp` pins today's behaviour rather than leaving it to
    be rediscovered.
15. **The palette is rebuilt whenever the document's set of model names changes,** which clears and
    refills a `QListWidget`. On a document with thousands of node models that is visible work on
    the path of an import. It was not measured.
16. **No keyboard navigation of the sheet.** Arrow keys scroll (the scroll area's own behaviour);
    there is no way to move between objects, nudge a selection, or place without a pointer.
17. **A link model that clashes is not detected, in `sim/ui/core` - but it cannot be reached from
    here.** `ImportNodeModel` tells identical from different - it answers `NameInUse` when the
    document already holds exactly that definition and `InUse` with the name of what differs
    otherwise - but `ImportLinkModel` answers `NameInUse` for any name it finds, whatever it
    holds. The fix belongs in `sim/ui/core` beside the node-model one.
    The *canvas* consequence this item used to claim - "placing a bus link from a library into a
    document that already has a different link model of that name quietly uses the document's own,
    and the canvas cannot tell" - is **not reachable**, and the fidelity review checked it rather
    than leaving a symptom for somebody to chase: when the document defines that name,
    `ui::Palette` marks the library's entry `shadowed` and makes its row unselectable, and
    `Palette::find` answers the unshadowed entry, whose `source` is empty - so
    `ensure_link_model` returns at its first line and `ImportLinkModel` is never submitted. The
    link is drawn with the document's own definition, which is the one already on screen.
    `test_canvas_review_fidelity.cpp` pins that, including that `link_models` is still one entry
    long afterwards.
