// The editor interface: everything an editor gets from the frame, and everything the frame
// asks of an editor.
//
// =========================================================================================
// WHAT YOU MUST IMPLEMENT, if you are writing the project, node, process, packet-format,
// scenario or results editor:
//
//   1. Derive from `Editor`. One class, one directory `sim/ui/app/<yours>`, one library
//      `netlab_ui_<yours>`. Add nothing to a shared file: `sim/ui/app/CMakeLists.txt` globs
//      your directory.
//   2. `tab_title()`      - what your tab is called. Called often; make it cheap.
//   3. `document_changed(scope)` - the document moved. `Edited`: one command applied, undone
//      or redone; the model is the same model, so a NAME is still the right kind of handle -
//      but not every name still resolves. A delete takes one away and `ui::RenameNode` moves
//      one, so look yours up again and be ready to find nothing (the outline drops its
//      selection when that happens). `Reloaded`: the document was replaced by File > Open or
//      File > New, everything you cached is rubbish and your selection has already been
//      dropped for you - rebuild. `Metadata`: only the file path or the
//      modified flag moved; you almost certainly ignore it. This is called on EVERY editor
//      after EVERY edit, including the editor that submitted it, so an edit looks the same to
//      you whoever made it, and you never update your own view inside your own handler.
//   4. `menu_actions()`   - optional. The QActions you want in the menu bar while your tab is
//      current. You own them (parent them to yourself); the frame only shows them. Return {}
//      if you have none. The frame asks ONCE, when the editor is added, so build them in your
//      constructor and change their text or enabled state rather than the list.
//   5. Report selection with `report_selection(...)`, which emits `selection_changed` only
//      when the selection really changed. That is what drives the shared attribute inspector,
//      so an editor that does not report a selection gets no property sheet.
//
// WHAT YOU MAY NOT DO: write to the model. `host()` hands you a `const model::Model&` and
// `submit()`; there is no other door. Every change is a `ui::Command` - see
// `netlab/ui/commands.hpp` for the set that exists, and add new commands to `sim/ui/core`,
// not here, so that what an edit DOES stays testable without Qt.
//
// And do not submit a command from inside `document_changed`: the host announces every edit it
// accepts, so an edit made from that handler announces itself, and an editor that answers every
// change with a change of its own does not stop. If a view needs the model normalised, do it in
// the command, in `sim/ui/core`, where it is tested.
//
// WHAT THE FRAME DOES FOR YOU, so that you do not write it again: the window, the tab bar,
// File open/save/save-as with the modified flag honoured, Edit undo/redo (an editor never
// calls undo - the Edit menu owns the history), the validity read-out in the status area, and
// the attribute inspector, which is driven by `model::AttrDef` and emits `ui::SetAttr` for
// you. If you find yourself building a property sheet, stop and use the inspector.
// =========================================================================================
#pragma once

#include <QList>
#include <QString>
#include <QWidget>

#include "netlab/ui/frame/host.hpp"
#include "netlab/ui/frame/selection.hpp"

class QAction;

namespace netlab::ui::frame {

class Editor : public QWidget {
    Q_OBJECT

public:
    explicit Editor(DocumentHost& host, QWidget* parent = nullptr);
    ~Editor() override;

    // --- what an editor must provide -----------------------------------------------------

    virtual QString tab_title() const = 0;
    virtual void document_changed(ChangeScope scope) = 0;

    // The actions this editor contributes to the menu bar while its tab is current. The editor
    // owns them. The default is none.
    virtual QList<QAction*> menu_actions() const { return {}; }
    // The menu those actions go under. Defaults to the tab title.
    virtual QString menu_title() const { return tab_title(); }

    // --- what the frame reads ------------------------------------------------------------

    const Selection& selection() const { return selection_; }

    // Called by the FRAME, and by nothing else, when the document has been REPLACED: every name
    // the selection could be holding belongs to a document that is gone, and the fact that the
    // new one happens to use the same name does not make it the same object. It clears the
    // selection without emitting, because `document_changed(Reloaded)` follows immediately and
    // whatever the editor selects while rebuilding is reported then.
    //
    // It is public because the frame is not a friend of this class, not because an editor should
    // call it: an editor that wants to drop its own selection calls `clear_selection()`, which
    // emits and so moves the inspector with it.
    void forget_selection() { selection_ = Selection{}; }

Q_SIGNALS:
    // Emitted only when the selection actually changes, so a connected inspector can rebuild
    // unconditionally without flickering through a drag.
    void selection_changed(const netlab::ui::frame::Selection& s);

protected:
    // Read the document. There is no non-const accessor, here or anywhere else an editor can
    // reach: this is the enforcement, not a convention.
    DocumentHost& host() const { return host_; }
    const model::Model& model() const { return host_.model(); }

    // Ask for an edit. `EditError::Ok`, or why it did not happen - on anything else the model
    // is untouched and the view should say so rather than pretend.
    EditError submit(CommandPtr command) { return host_.submit(std::move(command)); }

    // Ask for an edit that continues a GESTURE the user is still making - every move of a drag
    // after its first. The edit happens exactly as `submit`'s does; what differs is the history,
    // which takes the whole gesture as one entry. Use `submit` for the first edit of the gesture
    // and this for the rest; see host.hpp for why the editor is the one that gets to decide.
    EditError submit_coalescing(CommandPtr command) {
        return host_.submit_coalescing(std::move(command));
    }

    // Report what the user selected. A no-op when it is what was already selected.
    void report_selection(const Selection& s);
    void clear_selection() { report_selection(Selection{}); }

private:
    DocumentHost& host_;
    Selection selection_;
};

}  // namespace netlab::ui::frame
