# The application frame, and the contract an editor is written against

Status: built and tested, 2026-12-11, branch `sim/ui-frame`. Directory `sim/ui/app/frame`,
library `netlab_ui_frame`, executable `netlab-studio`, tests `netlab_ui_frame_tests`
(headless, `QT_QPA_PLATFORM=offscreen`).

This document is written for the author of the next editor. Sections 1 to 4 are the contract: if
you are writing the project, node, process, packet-format, scenario or results editor, you should
be able to work from them without reading the frame's source. Section 8 is the honest list of
what is not done.

The layering is `sim/docs/spec-ui.md` section 2 and is not negotiable here: `sim/ui/core` is
Qt-free and holds the rules, `sim/ui/app` is Qt 6 Widgets, and nothing under `sim/modules/` ever
sees either. With `-DNETLAB_BUILD_UI=OFF`, which is the default, `sim/ui/app` is not added to
the build at all and Qt is never looked for - measured, in a clean build directory: see 6.1 for
exactly what was run there, which is not the whole suite.

## 1. What the frame owns, and what an editor owns

| the frame owns | an editor owns |
|---|---|
| the window, the menu bar, the tab bar, the status area | one view, one tab, one directory |
| the open document and its path | nothing about files: an editor never learns where one is |
| the undo history: `Edit > Undo` and `Edit > Redo` | nothing about history: an editor never calls undo |
| continuous validation and its read-out | highlighting its own objects from `host().validity()` |
| the attribute inspector (section 4) | asking the inspector for nothing: it is driven by selection |
| `File` new / open / save / save-as, and the modified flag on close | reacting to `document_changed` |
| which editor's actions are in the menu bar | supplying those actions and owning them |

The rule behind the table: the frame owns everything that is true of the *document*, and an
editor owns everything that is true of its *view*. An editor that finds itself wanting to know
the file's name, or to save, or to undo, is about to duplicate something the frame already does
once for all of them.

## 2. `DocumentHost`: an editor's whole access to the document

`netlab/ui/frame/host.hpp`. Three functions, no Qt:

```c++
class DocumentHost {
public:
    virtual const model::Model& model() const = 0;   // read it
    virtual const ui::Validity& validity() const = 0; // what the validator says right now
    virtual EditError submit(CommandPtr command) = 0; // the only way to change anything
};
```

There is no non-const `model::Model&` anywhere an editor can reach, and no way to get at the
`ui::Document` behind the host. "An editor must not mutate the model" is therefore not a rule an
author has to remember; it is a thing the types do not let them write. This is the one piece of
the frame's API that must not be relaxed - if a later editor needs an edit the command set cannot
express, the answer is a new command in `sim/ui/core`, where what an edit DOES is testable
without a widget, never a back door here.

`submit` returns `EditError::Ok`, or why the edit did not happen; on anything else the model is
exactly as it was and **no notification is sent**, so a view must report a refused edit from the
return value rather than wait to be told.

There is a fourth function, added by the project canvas and defaulting to `submit`:
`submit_coalescing`, for every edit of one GESTURE after its first. It reaches
`ui::Document::run_coalescing`, so a drag that emits a move per mouse event is ONE undo entry
whose revert goes back to where the gesture started. It is a second entry point rather than
something `submit` works out for itself because only a view knows where a gesture begins - two
deliberate drags of one node a minute apart are two edits. A host that does not override it still
works; the drag is then many entries. `sim/docs/ui-canvas.md` 3.5.

Two guarantees worth relying on:

- the `model::Model&` **reference** is stable for the host's lifetime, `File > Open` included, so
  an editor may hold it;
- the model it refers to is **not** stable, so an editor may hold nothing *inside* it - no
  pointer, no iterator, no index - across a `ChangeScope::Reloaded`.

### 2.1 Hold names, not indices or pointers

A `Selection` (`netlab/ui/frame/selection.hpp`) is a kind plus an object name, plus a container
name for an object that lives inside a model (a module, a state, a packet field). It is named and
not pointed at for a reason an editor author will otherwise discover the hard way: an index into
`Model::nodes` stops meaning what it meant the moment a command deletes an earlier node, and a
pointer into the model dangles after an open. A name is what the model itself uses to refer to
objects (`Link::a`, `Override::target`, `StatSelection::scope`), it survives every edit that does
not rename the object, and a rename is a command that rewrites the references.

## 3. `Editor`: what you implement

`netlab/ui/frame/editor.hpp`. A `QWidget` subclass. One class, one directory
`sim/ui/app/<yours>`, one library `netlab_ui_<yours>`; `sim/ui/app/CMakeLists.txt` globs your
directory, so adding an editor needs **no edit to a shared file**.

| member | you | notes |
|---|---|---|
| `QString tab_title() const` | must | called often; keep it cheap |
| `void document_changed(ChangeScope)` | must | see 3.1 |
| `QList<QAction*> menu_actions() const` | may | the actions to put in the menu bar while your tab is current; you own them, parent them to yourself. The frame asks **once**, when your editor is added, so build them in your constructor and change their text or enabled state rather than the list |
| `QString menu_title() const` | may | defaults to `tab_title()` |
| `report_selection(const Selection&)` | protected, call it | emits `selection_changed` only when the selection really changed |
| `host()`, `model()`, `submit()` | protected, use them | section 2 |
| `selection()` | the frame reads it | your editor's current selection; the frame adopts it when your tab becomes current |

### 3.1 `document_changed`, and the one rule that keeps it cheap

```c++
enum class ChangeScope { Edited, Reloaded, Metadata };
```

- `Edited` - one command was applied, undone or redone. **The model is the same model**, so a view
  can update incrementally and an index keyed by NAME is still the right kind of index. It is not
  a promise that every name still resolves: a delete takes names away, and `ui::RenameNode`
  *moves* one, rewriting the links, overrides and statistic selections that referred to it. An
  editor that caches a name must therefore look it up again and be willing to find nothing - the
  outline does exactly that, and drops its selection when what it held has gone. Carrying a
  selection across a rename would need the command to be able to say what it renamed, which is a
  change to `ui::Command` in `sim/ui/core` and not something an editor can do for itself.
- `Reloaded` - the document was replaced (`File > Open`, `File > New`). Everything you cached is
  rubbish. Rebuild. Your selection has ALREADY been dropped: the frame calls
  `Editor::forget_selection()` on every editor before it tells any of them, so that an editor
  which keeps its selection across a rebuild cannot carry a name out of the closed document into
  the new one and re-select whatever now answers to it.
- `Metadata` - only the path or the modified flag moved. Almost every editor ignores it; the
  outline editor's handler is `if (scope == Metadata) return;`.

This is called on **every** editor after **every** accepted edit, **including the editor that
submitted it**. So an edit looks the same to you whoever made it, and you never update your own
view inside your own handler - submit the command and let the frame tell you. The reference
editor's delete handler is three lines and ends with a comment saying exactly that.

**Do not submit a command from inside `document_changed`.** The host announces every accepted
edit, so an edit made from the handler announces itself, and an editor that answers every change
with a change of its own does not stop. The frame does not guard against it, and that is a
decision: a guard would have to either swallow a notification, leaving some view stale, or
decide an order between editors. If a view needs the model normalised, normalise it in the
command, in `sim/ui/core`, where it is tested.

### 3.2 Registering one

```c++
FrameHost host(new_document());            // the host owns the document and outlives the window
MainWindow window(host);
window.add_editor(new MyEditor(host));     // takes ownership; the tab widget becomes the parent
```

`FrameHost` is constructed **before** the window and outlives it, so a widget destructor can
never run against a host that has already gone. Keep that order in your own tests.

Your `sim/ui/app/<yours>/CMakeLists.txt` needs nothing but this, and no shared file changes:

```cmake
add_library(netlab_ui_<yours> src/....cpp ${YOUR_HEADERS})   # headers listed, for AUTOMOC
target_include_directories(netlab_ui_<yours> PUBLIC include)
target_link_libraries(netlab_ui_<yours> PUBLIC netlab_ui_frame PRIVATE netlab_warnings)
set_target_properties(netlab_ui_<yours> PROPERTIES AUTOMOC ON)

add_executable(netlab_ui_<yours>_tests tests/....cpp)
target_link_libraries(netlab_ui_<yours>_tests PRIVATE netlab_ui_<yours> netlab_warnings Catch2::Catch2)
add_test(NAME netlab_ui_<yours>_tests COMMAND netlab_ui_<yours>_tests)
set_tests_properties(netlab_ui_<yours>_tests PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
```

Two things there are not decoration. The headers go in the source list because they are in a
different directory from the sources that implement them, which is the one case AUTOMOC does not
find a `Q_OBJECT` by itself - leave them out and the link fails on `vtable for ...`. And
`Catch2::Catch2`, not `Catch2::Catch2WithMain`: a `QApplication` has to exist before the first
widget, so copy `tests/test_main.cpp` from this directory.

### 3.3 The skeleton

```c++
namespace netlab::ui::myeditor {   // your own namespace, under netlab::ui
using frame::ChangeScope;
using frame::DocumentHost;
using frame::Editor;
using frame::Selection;

class MyEditor final : public Editor {
    Q_OBJECT
public:
    explicit MyEditor(DocumentHost& host, QWidget* parent = nullptr)
        : Editor(host, parent) {
        my_action_ = new QAction(QStringLiteral("Do the thing"), this);  // built once, here
        connect(my_action_, &QAction::triggered, this, &MyEditor::do_the_thing);
        rebuild();
    }

    QString tab_title() const override { return QStringLiteral("My view"); }

    void document_changed(ChangeScope scope) override {
        if (scope == ChangeScope::Metadata) return;   // the file moved, not the model
        rebuild();                                     // or update incrementally on Edited
    }

    QList<QAction*> menu_actions() const override { return {my_action_}; }

private:
    void rebuild() {
        for (const model::Node& n : model().nodes) { add_a_row(n.name); /* read, never write */ }
    }

    void do_the_thing() {
        const EditError e = submit(std::make_unique<MoveNode>("n1", 10, 20));
        if (e != EditError::Ok) { /* say so; the model did not move */ }
        // No rebuild here: the frame calls document_changed on every editor, this one included.
    }

    void add_a_row(const std::string& name) { (void)name; /* your view's own business */ }

    void on_user_clicked_something(const std::string& node_name) {
        Selection s;
        s.kind = Selection::Kind::Node;
        s.object = node_name;
        report_selection(s);   // the shared attribute inspector follows this
    }

    QAction* my_action_ = nullptr;
};

}  // namespace netlab::ui::myeditor
```

That skeleton is compiled, not written out: it is extracted from this document and built with
`-fsyntax-only` against the real headers. If you copy it into a namespace that is not under
`netlab::ui`, qualify `EditError`, `MoveNode` and `model::Node` as well.

### 3.4 The worked example

`sim/ui/app/frame/src/outline.cpp` (`OutlineEditor`, about 150 lines) is a complete, working
editor: the document's objects as a tree with the model's own subnet containment, a selection
that drives the inspector, one contributed action that submits `DeleteNode` / `DeleteLink`, and a
rebuild that keeps the user's selection when the object survives and drops it when it does not.
It is NOT the project editor - that is a canvas, and someone else's directory. It exists so that
the frame has something to run and so that this document has something to point at.

## 4. The attribute inspector

`netlab/ui/frame/inspector.hpp`. **Do not write a property sheet.** The frame has one, it is
shared, and an editor gets it for free by reporting a selection: the frame routes
`selection_changed` from the *current* tab to `AttributeInspector::set_target`. A selection in a
tab the user is not looking at does not move it.

What it does:

- the rows are the **schema**, in schema order: a node's attributes are its `NodeModel`'s
  `attributes`, a link's are its `LinkModel`'s. An attribute the object does not assign is still
  shown, with the schema's default, because that is the value the user is looking at.
- the attribute's `ValueKind` decides the editor: `Bool` a check box, `Enum` a combo box holding
  exactly the symbol list, `Int` / `Double` / `String` a line edit. `Compound` and `List` are
  containers whose children carry the values, so the sheet is a tree.
- an edit produces **one `ui::SetAttr` on the root attribute**, carrying the whole new value with
  the edited sub-value replaced. That is how a nested compound field is edited through a command
  set with a single attribute command, and it is why there is no `SetCompoundField`.
- editability is `model::validate`'s rule and not ours: `check_assignment` refuses an instance
  assignment to an attribute that is `derived` or not `promoted`, so those are shown read-only
  rather than offered and then refused. It is the **root** attribute's pair of flags that decides
  it, for every row of the subtree, because `check_assignment` reads the root's and never
  descends - a field of a compound carries `promoted = false` by default and that means nothing
  at all. The two list buttons go by the same flag as the value editors do (`Row::writable`); a
  nested list is editable exactly when its root attribute is, which is also what the validator
  will say when the document is saved.
- `model::kMaxValueDepth` is 32, and the walk is bounded by it. A document nested deeper is one
  the validator has already rejected - but `Document` holds whatever it is given, so the
  inspector still has to show it, and an unbounded walk there is a stack overflow rather than a
  complaint. Past the limit the row says so and stops.

Row paths - `"mtu"`, `"window.size"`, `"routes[2].metric"` - are the public handles:
`rows()`, `editor_for(path)`, `append_list_item(path)`, `remove_list_item(path, i)`.
`Int` and `Double` use a line edit rather than a spin box deliberately: an attribute's integer is
an `int64` whose declared range may be the whole of it, which `QSpinBox` cannot carry, and
`QDoubleSpinBox` would round `1.5e9` to a fixed number of decimals.

Two decisions that are behaviour, not taste, and that a reviewer should weigh:

- **a value outside a declared range is clamped to it** on commit, rather than applied and left
  for the validator to complain about. A property sheet that silently changes what you typed is
  not ideal; the alternative is a document that is invalid because of a widget, and a range is
  the one place the schema has already said what the legal answer is.
- **text that is not a number of the attribute's type is not an edit at all**: no command is
  submitted and the widget is put back to what the model says. No dialog. `"nan"`, `"inf"` and
  `"-inf"` count as "not a number of this type" even though `QString::toDouble` parses them:
  `model::check_value` requires a double to be finite, so a NaN would enter the document and
  leave it unsaveable, and a range clamp cannot stop it because every comparison against a NaN is
  false. Clamping `"inf"` to the declared maximum instead would be storing a number the user did
  not ask for.
- **the widget always shows what the document holds.** Text that parses to the value already
  there (`"007"` for 7, `" 7 "` for 7) submits nothing, and the widget is then put back as well -
  a sheet left displaying `007` for a document that holds `7` is the same kind of lie as a stale
  modified flag.

## 5. The window

`netlab/ui/frame/main_window.hpp`.

- **File**: New, Open, Save, Save As, Quit. Saving goes through `FrameHost`, not the window,
  because it moves the document's modified flag - the window holds a `const Document&` for the
  same reason an editor holds a `const Model&`.
- **Edit**: Undo and Redo, enabled from `Document::can_undo/can_redo`, with their text from
  `Document::undo_text()` / `redo_text()`, so the menu reads `Undo delete node_4` and says what
  it will take back.
- **Title**: `*net.nlm - NetLab`, the asterisk being the modified flag. Undoing back to the point
  the document was last saved at clears it, which `ui::core` already gets right.
- **Status area**: one label, `Model valid` or `Invalid: coordinates must be finite at node
  'n1'` from `Document::validity()`, recomputed after every edit. The validator's own path is
  positional (`nodes[2].x`), which is not what the user called the thing, so
  `frame::object_at_path` resolves it against the model and the raw path goes in the tooltip. It is a label and **never** a dialog: a
  model is *allowed* to be invalid while it is being built (you cannot draw a link before the
  node it ends on exists), and a tool that interrupts you about it is a tool you stop using.
- **Close**: a modified document asks Save / Discard / Cancel. Cancel keeps the window and the
  work; Save whose file dialog is cancelled abandons the close rather than quietly discarding.

### 5.1 How a headless test drives it, and why that shape

A modal dialog cannot be answered by a test, so each question the window asks is a function it
calls and a test replaces: `set_open_chooser`, `set_save_chooser`, `set_save_prompt`,
`set_error_reporter`. The defaults are the real `QFileDialog` and `QMessageBox`. Nothing in the
frame reaches a modal dialog by any other route, which is the whole reason the window is
testable at all - and it is worth keeping that property when you add a dialog of your own.

Every frame action has a stable `objectName` (`file.new`, `file.open`, `file.save`,
`file.save_as`, `file.quit`, `edit.undo`, `edit.redo`), so a test, or a later keyboard-shortcut
editor, can find one with `findChild<QAction*>`. `MainWindow::action(Action)` is the typed
equivalent for the frame's own code.

## 6. Tests

`netlab_ui_frame_tests`, Catch2 with its own `main()` (a `QApplication` has to exist before the
first widget), `QT_QPA_PLATFORM=offscreen` set on the ctest test and defaulted in the binary.
**43 test cases, 4533 assertions**, measured by running the binary at this revision - 27
cases when this section was written, the rest added by the robustness review that followed and
then by the canvas's cost review, which found the attribute sheet quadratic in the SIZE OF THE
SCHEMA and, worth more than the fix, found that this suite's own cost case could not have seen
it: it built a document wide in the wrong dimension. Both the fix and a case that fails without
it are here.

They drive the frame the way a user does - find the `QAction`, trigger it, look at what the
document and the widgets then say - rather than calling internal helpers:

- `test_frame.cpp`: every editor is told about every edit and a refused edit notifies nobody;
  undo and redo move the model and the menu text follows them; the title's modified marker
  through an edit, a Save As (which announces `Metadata` and nothing else) and an undo back to
  the saved state; closing a modified document
  with each of the three answers, including a Save whose file dialog is cancelled; `File > Open`
  replacing the document, dropping the selection and the history, and reporting a file that is
  not a model; `File > New`; the status area carrying an invalid model without one dialog; an
  editor's menu appearing only while its tab is current; the inspector following the current
  editor and ignoring a background tab; the outline's containment, selection survival and
  selection drop on delete; and `object_at_path` over its whole edge - a stale index, a path
  that names no canvas object, a negative index and one too large for `std::size_t`.
- `test_inspector.cpp`: the row list against the schema exactly; an edit of **each** attribute
  type and the command it produces, by name, plus the model value afterwards; a compound field
  and a list element's field editing through their root with the siblings intact; list append and
  remove, including that an appended compound element is one the validator accepts; range
  clamping; non-numeric text; a missing target and a target kind with no interface; and a schema
  nested 60 deep bounded at 32 rows; and a LINK target, whose attributes come from the link
  model rather than the node model and whose command carries the other `SetAttr::Target` - with
  the node of the same name-space checked to be untouched, because a target mix-up would
  otherwise pass every other assertion.

- `test_editor_contract.cpp`: the places where "it works" and "it works correctly" came apart,
  each test written against a rule this document states and each one a failing test before the
  fix beside it. A document replaced by one that uses the SAME names leaves no selection behind,
  and the row the user clicks next reaches the sheet. A list nested in a promoted compound can be
  grown and shrunk, and one under an attribute that is not promoted offers neither - by the
  button's enabled state and by the API, with the document still valid afterwards. `"nan"`,
  `"inf"` and `"-inf"` are not edits. A value edit leaves the widget showing what the document
  holds, and does not rebuild the sheet under the widget it came from - checked against a
  document whose assigned value has the wrong KIND for its list attribute, which is the shape
  that used to force a rebuild on every refresh. The modified flag through a save point in both
  directions, including an edit made from before it, which discards the branch the save was on.
  Deleting a node a scenario refers to: invalid, unsaveable, reported in the status area and
  nowhere else, and undone back to a model that compares equal - every list in its original
  order. A rename moving a name an editor was told it could cache (item 13 and the note in
  3.1). And a subnet parented below itself, which used to hang the outline's constructor
  outright: `QTreeWidgetItem::addChild` does not refuse a loop, and the walks over the item tree
  that follow do not terminate.

The host in the inspector's tests is eleven lines of test code, which is the point of
`DocumentHost` being three functions wide and Qt-free: the sheet is exercised with no window, no
tabs and no menus. Write your editor's tests the same way.

One check worth repeating when you touch the frame: the tests were confirmed non-vacuous by
mutation - replacing the undo menu's text with a constant `"Undo"` fails 3 assertions in 2 test
cases.

### 6.1 What was measured, and with what

- GCC 15, `-DNETLAB_BUILD_UI=ON`, ASan+UBSan, `-Wall -Wextra -Wpedantic -Wshadow -Wconversion
  -Werror`: the whole tree builds and the WHOLE suite passes - `ctest -j2 --timeout 9000`,
  **34/34, 0 failed, 1637 s**, the two long validation gates included (`netlab_validate_suite`
  792 s, `netlab_validate_case_eth_coax_collisions` 1259 s). `netlab_ui_frame_tests` is 0.16 s
  of that. Four of this branch's commits landed after that run started, so its copy of the
  frame's test binary is a few revisions old; the binary was rebuilt and re-run after each of
  them, under GCC and under Clang.
- The tests are leak-free under LeakSanitizer, and LeakSanitizer is really on here: a
  deliberately leaking two-line program built with the same `-fsanitize=address` reports its 16
  bytes and exits 1, which is the check that makes "no leaks" mean something. Widgets are either
  on the stack or parented, so the window's children go with it.
- 20 consecutive runs of `netlab_ui_frame_tests`, plus `--order rand` and `--order decl`: no
  failure, no flake.
- Clang 21, same options, separate build directory: `netlab_ui_frame`, `netlab-studio` and both
  UI test binaries build with no warning, and `netlab_ui_core_tests` and
  `netlab_ui_frame_tests` pass.
- `-DNETLAB_BUILD_UI=OFF` (the default), clean build directory: configures without looking for
  Qt at all - `ui/app` is not added and the configure log contains no mention of Qt - and
  `netlab_ui_core_tests` builds and passes there. The whole suite was NOT re-run in that
  directory; it was run in the `UI=ON` one, which is the stricter of the two.
- Each of the six public headers compiles on its own (`-fsyntax-only` on a translation unit that
  includes nothing else), so an editor author can include the one they need without discovering
  an include order.
- TSAN was not run and is not applicable: the frame starts no thread and the engine runs in
  another process by design (`spec-ui.md` 4.6), which is not built yet.
- **A real `.nlm`, end to end**: `sim/build-frame/modules/model/cli_rt/a.nlm`, which the model
  module's own tests write, opened through the window's `File > Open` path and rendered. It
  loads (`sample`, 3 nodes, 2 links, valid), the outline shows its nested subnets
  (`campus > lab > h2`) and both links, and selecting `h1` gives 11 rows: `rate` 250, `mode` as
  an enum combo reading `slow`, an empty `label`, `ports` as a 2-element int list with both
  elements editable, `cfg` as a compound with its two fields, and `capacity` and `fixed`
  greyed - they are the document's derived and unpromoted attributes. Nothing in that sentence
  was built by a test of mine; it is another module's fixture read by this one.
- The executable by hand, offscreen: `netlab-studio --version` prints `NetLab 0.1` and exits 0;
  with a valid `.nlm` it opens the document and stays up; with a file that is not a model it
  exits 2 and prints `netlab-studio: <path> could not be opened: not an .nlm file (missing
  identifier)`.

## 7. Clean room

`sim/CONTRACT.md` governs, and it binds hardest here, because an interface is the part of a
product that most visibly takes its ancestor's shape. Nothing in this directory is traced,
transcribed or copied from the reference product: no screenshot was consulted while building it,
no dialog is reproduced, no menu text is transcribed, no icon exists at all (the frame ships no
image files), and no symbol of theirs appears. What was taken from studying what a network
modelling tool has to DO is in `sim/docs/spec-ui.md`, in our own words, and every name here
(`Editor`, `DocumentHost`, `AttributeInspector`, `ChangeScope`, `OutlineEditor`) is ours.

Qt 6 Widgets is used under LGPL v3, dynamically linked against the system Qt, not vendored, not
statically linked, nothing of its source copied into this tree. No QML, no Quick, no WebEngine,
no Qt Charts.

## 8. What is NOT done

1. ~~**No real editor exists yet.**~~ The **project canvas** is built: `sim/ui/app/canvas`,
   `sim/docs/ui-canvas.md`, and it is `netlab-studio`'s first tab. The node, process,
   packet-format, scenario and results editors are still to come. `OutlineEditor` remains the
   worked example of the API, beside a real editor written against it.
2. **One document per window.** `FrameHost` holds one `ui::Document`. Several documents open at
   once would be several windows, and nothing supports that yet; `ui::core` would not need to
   change for it.
3. **The inspector covers nodes and links only.** `Selection::Kind::Module`, `State` and `Field`
   are in the enum and the sheet says "not inspectable yet" for them. Module attributes are a
   `Module::attrs` list against the process model's `attributes`, which needs a command for
   module attributes in `sim/ui/core` - `SetAttr::Target` has `Node` and `Link` and nothing else.
   That is the next thing to add, and it belongs in `ui/core`.
4. **Position and name are read-only in the inspector.** A node's `x`, `y`, `name`, `subnet` and
   `node_model` are model fields rather than attributes, and moving or renaming is `MoveNode` /
   `RenameNode` - the canvas's job. The inspector does not show them at all today, which is a gap
   a user will notice before they notice anything else on this list.
5. **No scenario or statistic editing, no run, no results.** `Scenario`, `StatSelection` and
   everything in section 4.5-4.6 of the specification are untouched here.
6. ~~**Nothing highlights the offending object yet.**~~ The canvas does:
   `frame::object_at_path` turns the validator's path into a `Selection`, the status area says it
   in words, and `CanvasEditor` rings that object on the sheet when it is in the current scope
   (`sim/docs/ui-canvas.md` 3.10). No other editor draws anything from it yet.
7. **A list element cannot be reordered or inserted**, only appended and removed. Reordering is
   expressible through `SetAttr` exactly as append is; it just needs a gesture.
8. **No settings, no window-state persistence, no recent-files list, no keyboard-shortcut
   editing, no toolbar, no icons, no dock layout saving.** The actions carry standard key
   sequences (`QKeySequence::Open` and friends) and nothing else.
9. **No undo-stack depth limit.** `ui::core` keeps every command, and a command that recorded a
   deleted subnet's contents is not small. A long session on a large model will grow.
10. **`main()` is not covered by the test suite.** It is 30 lines with no logic of its own, and
    everything it does is reachable from a test without it, but the three command-line paths
    were checked by hand (6.1) and not by ctest. A test for them would have to start a process.
11. **The window has never been used, only rendered.** Everything ran under
    `QT_QPA_PLATFORM=offscreen`. It was rendered once to a PNG (`QWidget::grab`, a throwaway
    program kept out of the repository) and looked at, which is how the following are known:
    the menu bar carries File, Edit and the current editor's own menu; the outline shows the
    subnet containment with the node rows inside it; the sheet shows a check box, a ranged int
    with its units in the label, an enum combo, a nested compound and a list element's fields;
    the status bar reads `Model valid` and `not saved yet`. A second render, of a model made
    invalid by a `MoveNode` to a non-finite coordinate with the `routes` list row selected,
    shows `Invalid: coordinates must be finite at nodes[2]` in the status area with no dialog
    anywhere, and `Add item` live while `Remove item` is not - which is the rule, since the
    selected row is the list and not one of its elements. What is NOT known is anything
    interactive. One thing the render made obvious was fixed by it - the outline's object column
    elided a link's row to `link_1: wkst...` and now sizes to its contents - and one is left:
    the sheet's value column runs to the dock's edge with no margin, which needs an eye on a
    real display rather than a guess at a 1000x620 offscreen render.
12. **An invalid document cannot be saved at all, and only the status line says why.**
    `model::write_file` validates before it writes, so `File > Save` on a document the status
    area is complaining about fails and is reported through the error reporter. That is the right
    behaviour - half a file is worse - and the Save action is deliberately left enabled, because
    a user is allowed to try and the message names the object. It is listed here because it is
    the one case where "a model is allowed to be invalid while it is being built" has a cost that
    is not visible until the user reaches for Save.
13. **A delete leaves a scenario pointing at what it deleted.** `ui::DeleteNode` takes the node's
    links with it and brings them back exactly, but a `Scenario`'s `Override` and `StatSelection`
    that named the node are left behind, so the document is invalid - and unsaveable, per item
    12 - until the delete is undone. There is no scenario editor yet, so undo is the only repair.
    `ui::RenameNode` already rewrites both of those lists, so the asymmetry is an oversight
    rather than a decision; the fix belongs in `sim/ui/core` beside the rename, where it is
    testable without Qt. `tests/test_editor_contract.cpp` pins today's behaviour, undo included.
14. **An assignment the schema does not know cannot be seen or removed.** The sheet's rows come
    from the node or link model's `attributes`, so an entry in an object's `attrs` that names no
    attribute of its model has no row. The document is invalid and the status area names the
    object (`object_at_path` resolves `nodes[0].attrs[0].name` to the node), but there is no row
    to look at and no way to clear it: `ui::ClearAttr` exists in the command set and nothing in
    the frame submits one. A document in that state is repairable only by undo. Showing the
    strays as read-only rows with a clear action is the obvious answer and wants a decision about
    how they should look before it is written.
15. **A failed redo is not announced.** `ui::Document::redo` drops a command whose `apply` fails
    rather than putting it back, and `FrameHost::redo` announces nothing when it returns false,
    so the Edit menu would keep a Redo item for a command that is no longer there. It needs the
    model to have moved underneath the stack to happen at all, which nothing in the frame can
    do - every edit goes through the document - so it is recorded rather than worked around.
