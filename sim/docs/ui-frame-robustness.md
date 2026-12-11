# The application frame under load, under attack, and over a long session

Status: review record, 2026-12-11. This is a reviewer's document for `sim/ui/app/frame`;
`sim/docs/ui-frame.md` is the builder's and remains the contract. Nothing here changes that
contract. What it records is what the frame does when the document is the size the specification
calls ordinary, when the document is one the validator has already refused, and when the session
has been going for an hour - plus the seven defects that found and what was changed.

Everything below was measured on the build server (32 cores, shared; load average 1.6 to 13.7
across the runs, stated per figure where it matters), GCC 15, `-DNETLAB_BUILD_UI=ON`, ASan+UBSan
on, Qt 6.10.2, `QT_QPA_PLATFORM=offscreen`. The tests are
`sim/ui/app/frame/tests/test_robustness.cpp`, 14 cases, and they are in the same binary and the
same ctest test as the builder's.

## 1. What was wrong

### 1.1 A cyclic subnet chain hung the editor for ever (fixed)

`OutlineEditor::rebuild` mirrored `Subnet::parent` one `QTreeWidgetItem::addChild` per subnet. It
guarded the case of a subnet that is its own parent. It did not guard a cycle of two:

```
subnets: a (parent b), b (parent a)
  b->addChild(a)   // fine
  a->addChild(b)   // never returns
```

`QTreeWidgetItem::insertChild` walks the inserted item's own subtree to hand down the view
pointer. The walk is a stack, so when the item graph closes a cycle it pops one item and pushes
one item for ever, at constant memory - a spin, not a crash, with no ASan report and nothing in
the log. Verified against Qt 6.10.2 with two bare `QTreeWidgetItem`s and no NetLab code in the
program; verified again through the frame, where `new OutlineEditor(host)` was still running
after eleven minutes of CPU.

`model::validate` rejects a cyclic parent chain and `ui::Reparent` refuses to create one
(`is_at_or_below` walks the chain with a bound), so no file and no command can deliver this
today. It is reachable because `ui::Document` accepts any `model::Model` - which is deliberate,
and which `host.hpp` states as a guarantee: a document is ALLOWED to be invalid while it is
being built. The frame's own test suite constructs invalid documents directly, and the next
command set is the one that will need to move subnets about.

Fixed by resolving each subnet's depth once, with the same three-colour marking the validator
uses, before any item is linked. A subnet whose chain is cyclic is shown at the top level. No
object is dropped: the status area is already saying the document is invalid, and the view's job
is to show the user what they have, not to decide it does not exist.

### 1.2 A deep subnet chain overflowed the stack (fixed)

Nothing in the `.nlm` format or in `model::validate` limits how deep subnets nest. A chain of
100 000 of them is a VALID model in a file of a few megabytes, and `QTreeView` lays an expanded
tree out by recursing once per level:

```
SUMMARY: AddressSanitizer: stack-overflow
  #245 QTreeViewPrivate::layout(int, bool, bool)
  #246 QTreeViewPrivate::layout(int, bool, bool)
  ...
```

20 000 levels survived (0.85 s), 100 000 did not. Fixed with `OutlineEditor::kMaxDepth` (64): a
subnet deeper than that is shown at the top level, so the depth of the TREE is bounded whatever
the document does. 100 000 subnets now show and tear down in 2.9 s with every one of them
carrying a row, and the test asserts that no item sits deeper than the bound.

### 1.3 The property sheet was quadratic, and unbounded (fixed)

A list attribute's element count is not limited either. A 20 000-element integer list is a valid
value in a file under a megabyte. Selecting the node that carried one took **430 304 ms - seven
minutes** - and produced 20 001 rows, each with its own tree item and its own `QLineEdit`.

Two causes, both fixed:

- `AttributeInspector::row_value` copied the root attribute's whole value before reading one
  element out of it, so building *n* rows cost *n* deep copies of the list: quadratic. It now
  reads through the assignment and copies only the sub-value it returns.
- There was no limit on rows. `kMaxListRows` is 256; the elements past it are counted in one row
  that says how many they are, which is the decision `kMaxValueDepth` already makes about a value
  that nests too far.

One consequence to know about: `Add item` on a list already past 256 appends to the model
correctly but the new element has no row, so the user sees the count on the summary row go up and
nothing else. Insert and reorder are already on the builder's not-done list; whoever adds them
should give the sheet a way to page through a long list at the same time.

Same document, after: **28 ms** and 257 rows. An element that is shown still edits through its
root attribute with the 19 744 that are not shown left exactly as they were, which the test
asserts.

End to end, outside the test suite, on the worst case rather than the one a ctest can afford: a
real 6 MB `.nlm` written by `model::write_file` with a **100 000**-element list attribute, opened
through the window's `File > Open` and the node selected - 190 ms to open, 138 ms to select, 257
rows. The same selection before the fix would have been in the region of three hours (the cost
was quadratic, and 20 000 took seven minutes).

### 1.4 The property sheet was also quadratic in the SCHEMA (fixed)

The same shape of defect, one layer up, and unlike a 20 000-element list this one is authored
rather than hostile: a rich device model with hundreds of promoted attributes is an ordinary
thing to write. `row_value` looked the root attribute's definition up in the node model's
`attributes` and its assignment in the object's `attrs`, by name, once per row - so *n* rows cost
*n* scans of an interface of size *n*, and `refresh()`, which runs after every accepted edit, did
it again.

| declared attributes | select the node | per refresh (= per edit) |
| --- | --- | --- |
| 500 before | 90 ms | 19.5 ms |
| 500 after | 30 ms | 1.7 ms |
| 2000 before | 1069 ms | 259 ms |
| 4000 before | 2492 ms | 1163 ms |
| 4000 after | 198 ms | 12.4 ms |

A row now carries where its root attribute SAT in both lists when the row was built, checked
against the name before it is used and falling back to the scan when it misses - which it can
only do when a `ClearAttr` erased an earlier assignment or the document was replaced, because
`SetAttr` appends and does not move what is already there. The positions come from one pass over
the assignment list per sheet rather than one scan per row. Eight times the interface is now 6.7
times the work; it used to be 60.

### 1.5 One edit cost the whole document (fixed)

`OutlineEditor::document_changed` rebuilt the tree on every `Edited`. On 2000 nodes and 4000
links that is 49 ms of teardown and rebuild for an edit the outline does not show at all - an
attribute, or a drag, which is the edit a canvas produces sixty times a second.

Fixed by keeping the strings the tree was built from and comparing them: a string compare per
shown field, no allocation, and an exact comparison rather than a hash, because a hash collision
here would leave the view showing an object the document no longer holds. One edit's whole cycle
went from **46.9 ms to 9.6 ms**; what is left is not in this directory (see 3.1).

For the record, the whole of the 2000-node / 4000-link / 100-subnet figure set after all seven
fixes, at load average 1.5: `model::validate` on construction 11.8 ms, window and outline built
69.8 ms, selecting a node 0.95 ms, one edit's whole cycle 10.4 ms, a thousand edits 10.3 s, a
thousand undos 10.3 s. The first hundred of those edits cost 1029.6 ms and the last hundred
1041.3 ms, which is the test's actual assertion: an edit with nine hundred edits behind it costs
what an edit with none behind it costs. The test does
not assert a time for this - it asserts that the tree's item pointers are unchanged after an
attribute edit and after a move, and that they ARE changed after a rename and a delete.

### 1.6 `File > Open` could leave an object unselectable (fixed)

`OutlineEditor::rebuild` keeps the selection when an object of that name survives. On
`ChangeScope::Reloaded` that is the wrong question: a name that matches in a different document
is not the same object, and after opening the file that is already open EVERY name matches. The
frame drops the inspector's target on `Reloaded`, so the two then disagreed - and because
`Editor::report_selection` emits only on a change, clicking the still-highlighted row did not
bring the sheet back. The outline now clears its selection on `Reloaded`.

### 1.7 A double the format cannot hold was accepted as an edit (fixed)

`QString::toDouble` reports **success** for `"nan"`, `"inf"`, `"-inf"` and `"NaN"`.
`model::validate` requires a double attribute to be finite, and `model::write` validates before
it serialises, so typing `nan` into any double attribute cost the user the ability to save the
document. Worse, the attribute then differed from itself (`NaN != NaN`), so the inspector's "the
widget says what the model says, so this was not an edit" check failed every time focus passed
through that field: another undo step and another modified flag per tab-through, without the user
touching anything.

Now treated like `"twelve"`: not a number of this type, the model is left alone, the field is put
back to what the model says.

## 2. What held up

Stated as findings in the other direction, because they are the claims that were worth attacking
and survived.

- **`model::load_file` validates fully.** Every hostile-input case on the review list - an
  attribute tree 32 deep, a node whose subnet does not exist, a link to a deleted node, a name
  with a newline or 256 characters, a cyclic parent chain - is refused by the loader with a
  message, and the frame reports it and keeps the document that was open. The widgets' hostile
  input is not a file; it is an in-memory document, which is why 1.1 matters and why the tests
  build their broken models directly.
- **A long session does not grow.** With the sanitizer's quarantine turned down to 1 MB so that
  the figure means something, a thousand edits on the 2000-node project through the whole window
  cost 34 MB of RSS - allocator churn from a thousand revalidations, not a stack of a thousand
  documents - and the thousand undos that followed left the model and the view exactly as the
  first edit found them. With no widgets at all, one copy of that document is 1180 kB and a
  thousand commands on top of it come out BELOW the noise floor (-9.4 MB, because the allocator
  returns the churn). The claim the test makes is the exact one: the stack is a thousand deep,
  all thousand undo, and `Model` then compares equal with its defaulted `operator==`.
- **The undo stack is commands, not snapshots.** One copy of a 2000-node document is 1188 kB of
  RSS; a thousand commands on top of it are below the noise floor of the measurement (the figure
  came out NEGATIVE, -16 MB, because the allocator returns the churn of a thousand
  revalidations). Nothing in `sim/ui/core`'s command set copies a model.
- **Nothing holds a pointer or a reference into `model::Model` across a command.** Checked every
  one: `AttributeInspector::write_row` finishes with `root_def` before it submits; `commit` takes
  its `Row` by value with a comment saying why; `append_list_item` and `remove_list_item` copy
  the row before writing; the two button handlers copy the index out of the row before the call
  that invalidates it. `Selection` carries names.
- **The host outliving the window is safe.** `~MainWindow` clears the observer; every edit route
  on the host then works with nothing listening, including `reset`.
- **A refused edit notifies nobody and changes nothing**, on a broken document as on a good one.
- **The window's command line is robust.** `netlab-studio` with a missing path, a directory, an
  empty file and 4 kB of `/dev/urandom`: each reported on stderr with exit 2, no crash under
  ASan. And 2000 bit-flipped mutants of a real `.nlm` (1 to 8 flips each) through the window's
  `File > Open`: 71 still loaded, 1929 were refused with a reported error, nothing crashed, hung
  or tripped a sanitizer. A longer run of 10 000 mutants (1 to 12 flips each) that also drove the
  outline and the inspector over **every row** of each of the 260 that loaded - 9088 property
  sheet rows built in all - likewise finished alive with nothing reported.
- **A widget destroyed while its own signal is in flight is survivable, but by Qt's mechanism
  rather than by the frame's design.** An editor that reports a selection from inside
  `document_changed` - which the contract allows; only submitting is ruled out - makes the
  inspector rebuild while `QLineEdit::focusOutEvent` is still on the stack. It holds because Qt
  defers an index widget's destruction with `deleteLater`. Anything in a later editor that
  deletes a widget itself in a signal handler does not get that protection. There is a test on
  the real focus-out path, not on a hand-emitted signal.
- **TSAN is genuinely not applicable.** `grep` for `QThread`, `std::thread`, `QProcess` and
  `QTimer` over `sim/ui` returns nothing: the frame starts no thread, no timer and no process.
- **There is no run driver to review.** `spec-ui.md` 4.6 is unbuilt, nothing in the frame spawns
  anything, so none of "a simulation that is cancelled, that crashes, that writes nothing, that
  outlives the editor" exists yet to be got wrong.

## 2.1 Two things that are not defects but are worth a reader knowing

- **One host, one window.** `MainWindow`'s constructor installs itself as the host's single
  observer, so a second window on the same host silently stops the first one from updating, and
  destroying the second clears the observer the first was relying on. "One document per window"
  is on the builder's not-done list and nothing in the frame creates a second window, so this is
  a trap for whoever adds one rather than a bug today.
- **`set_save_prompt(nullptr)` discards work silently.** `confirm_discard` returns true when
  there is no prompt installed. `use_dialogs()` always installs one and only a test can remove
  it, so again: a trap, not a bug.

## 3. What is still wrong, and is not in this directory

### 3.1 Revalidating the whole model after every edit costs 10-16 ms at 2000 nodes

`ui::Document::run`, `undo` and `redo` each call `model::validate` over the entire document. That
is the whole of what is left of the per-edit cost: 10.8 ms measured for one validate of a
2000-node, 4000-link model, and 16.0 ms per edit averaged over a thousand edits with no widgets
in the process at all. It is correct, it is linear, and it is fine for a click. It is not fine
for a drag: a canvas that submits a `MoveNode` per mouse move will get 60 validations a second of
a document whose structure the move cannot have changed, and that is the editor the next wave is
writing. The fix belongs in `sim/ui/core` - validate lazily, when someone asks for `validity()`,
or revalidate only what a command can have touched - and it is testable there without Qt.

### 3.2 `sim/HANDOFF.md` still does not mention the frame

Unchanged from the builder's report, and still not either reviewer's directory.

## 4. The tests

14 cases in `tests/test_robustness.cpp`, in the frame's existing test binary and ctest test.
Three rules they follow:

1. **No wall-clock assertion that can flake.** Timings are printed with `WARN`. What is asserted
   is the SHAPE of a cost - a document ten times larger must not be a hundred times the work -
   or an exact fact that stands in for the cost, like a tree item keeping its address because
   nothing was torn down.
2. **Nothing may disappear.** Every hostile-document case asserts a row per object the document
   holds, because the failure mode that matters more than a slow view is a view that quietly
   shows the user less than they built.
3. **The fixes are demonstrated by the test that used to fail.** 1.1 hung, 1.2 aborted under
   ASan, 1.3 took seven minutes, 1.4 failed its scaling bound by a factor of three, 1.6 and 1.7
   failed an assertion. The depth in 1.2 is 100 000 rather than 20 000 for exactly that reason:
   20 000 did not reproduce it.

No flake: three runs with `--order rand` and one with `--order decl`, all 31 cases, 3381
assertions, no failure. Leak-free under LeakSanitizer, which is on by default here and really
works - a deliberately leaking two-line program built with the same flags reports its 16 bytes
and exits 1. The whole frame suite is 31 cases and
3375 assertions after this work, up from 17 and 259.
