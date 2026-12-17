// The process editor: one `model::ProcessModel`'s state machine, as a diagram that can be edited.
//
// This is the editor the product is really about. A process model is a finite state machine with
// the user's own code in the states and on the transitions, and two things about it are not
// presentation and are drawn as such:
//
//   * FORCED or UNFORCED. An unforced state blocks in the middle of its code and is where the
//     next interrupt resumes; a forced one runs and leaves in the same invocation. That is the
//     whole execution model, so the two are drawn differently - solid against hollow - and said
//     in words under the circle and in the panel.
//   * THE ORDER OF A STATE'S TRANSITIONS. `FsmEngine` takes the first transition whose condition
//     holds, so two transitions out of one state in the wrong order are a different program. The
//     order is NUMBERED on the diagram, listed in the panel, and movable one place at a time.
//
// What this class owns: which process model is being shown (by NAME), the panel that edits the
// selected state or transition, the actions in the menu bar, the warning list and the status
// line. What it does not own: the document, the file, the history (the frame), where anything is
// drawn (`ui::layout_fsm`), and what an edit DOES (a `ui::Command` in `sim/ui/core`). There is no
// non-const `model::Model` anywhere in this directory.
#pragma once

#include <QList>
#include <QString>
#include <cstddef>
#include <optional>
#include <string>
#include <vector>

#include "netlab/process/fsm.hpp"
#include "netlab/ui/code_block.hpp"
#include "netlab/ui/diagnostics.hpp"
#include "netlab/ui/frame/editor.hpp"
#include "netlab/ui/model_compile.hpp"
#include "netlab/ui/process/code_edit.hpp"
#include "netlab/ui/process/code_window.hpp"
#include "netlab/ui/process/fsm_diagram.hpp"

class QAction;
class QCheckBox;
class QComboBox;
class QGroupBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;

namespace netlab::ui::proc {

using frame::ChangeScope;
using frame::DocumentHost;
using frame::Editor;
using frame::Selection;

class ProcessEditor final : public Editor {
    Q_OBJECT

public:
    explicit ProcessEditor(DocumentHost& host, QWidget* parent = nullptr);
    ~ProcessEditor() override;

    QString tab_title() const override { return QStringLiteral("Process model"); }
    QString menu_title() const override { return QStringLiteral("Process"); }
    void document_changed(ChangeScope scope) override;
    QList<QAction*> menu_actions() const override { return actions_; }

    // --- what a test reads and drives ------------------------------------------------------

    FsmDiagram* diagram() const { return diagram_; }
    QComboBox* chooser() const { return chooser_; }
    // Which process model is shown, by name. Empty when the document has none.
    const std::string& process_model() const { return pm_; }
    void set_process_model(const std::string& name);
    // The codec's complaint, in the words the user sees - including the dotted path of the field
    // it refused. Empty when the machine was read.
    QString banner() const;
    QString status() const;

    QLineEdit* name_field() const { return name_; }
    QCheckBox* forced_box() const { return forced_; }
    QPushButton* initial_button() const { return initial_; }
    CodeEdit* enter_field() const { return enter_; }
    CodeEdit* exit_field() const { return exit_; }
    CodeEdit* condition_field() const { return condition_; }
    CodeEdit* executive_field() const { return executive_; }
    QListWidget* order_list() const { return order_; }
    QListWidget* warning_list() const { return warnings_; }
    QPushButton* earlier_button() const { return earlier_; }
    QPushButton* later_button() const { return later_; }
    // --- the author's code, in windows of its own (section 3.6) -----------------------------

    // Opens - or raises - the window on one block of the process model being shown. For a state
    // or a transition block the DIAGRAM's selection says which one; for a model-wide block there
    // is nothing to select. Says why in the status line and opens nothing when the block is not
    // there.
    void open_code_window(CodeBlock block);
    // The window open on that block, or nullptr. Blocks are compared by `CodeBlockRef::
    // same_block`, so a window is found whatever has happened to its fingerprint since.
    CodeWindow* code_window(const CodeBlockRef& ref) const;
    const QList<CodeWindow*>& code_windows() const { return windows_; }

    // Compiles the process model being shown and shows what the compiler said: on the state or
    // transition in the diagram, and at the author's own line in every open window. The action
    // behind it is `process.compile`.
    void compile_now();
    const DiagnosticSet& diagnostics() const { return diagnostics_; }
    // Which process model the diagnostics are about. A diagnostic belongs to the code that was
    // compiled, so showing it against another model's diagram would be a lie.
    const std::string& diagnostics_of() const { return diagnostics_pm_; }

    QGroupBox* state_panel() const { return state_box_; }
    QGroupBox* transition_panel() const { return trans_box_; }
    QAction* action(const QString& object_name) const;

private Q_SLOTS:
    void on_chooser_changed(int index);
    void on_diagram_selection();
    void on_connect(const QString& from, const QString& to);
    void on_move(const QString& state, double x, double y, bool continuing);
    void on_arrange();
    void on_add_state();
    void on_delete();
    void on_toggle_forced();
    void on_start_here();
    void on_move_earlier();
    void on_move_later();
    void on_name_committed();
    void on_enter_committed();
    void on_exit_committed();
    void on_condition_committed();
    void on_executive_committed();
    void on_order_row(int row);
    void on_warning_row(int row);
    void on_state_activated(const QString& name);
    void on_commit_requested(netlab::ui::CommitTrigger trigger);
    void on_code_window_closed();
    void say(const QString& text);

private:
    // Everything the panels show, re-read from the document. `reloaded` rebuilds the chooser as
    // well, because the document itself has been replaced.
    void rebuild(bool reloaded);
    void refresh_panels();
    void refresh_warnings();
    void refresh_actions();
    // What the diagram's selected transition WAS, so that an index can be checked against it
    // after an edit. A transition has no name in the format, and this is the nearest thing.
    static std::string fingerprint(const process::TransitionDef& t);
    void follow_transition();
    // Submits and says what happened. `NothingToDo` is success with nothing to report.
    bool send(CommandPtr command, const QString& done);
    // `send`, for an edit that changes the FIELDS of the transition the panel is loaded for -
    // which changes its fingerprint, and therefore its identity to `follow_transition`. `after`
    // is the transition as it will be once the edit is in, and the fingerprint is moved to it
    // BEFORE submitting, because `submit` announces synchronously. Without that the editor looks
    // for the transition it was showing, finds the PRE-edit contents nowhere, and either lets the
    // selection go or - when some other transition happens to hold exactly those contents - moves
    // the panel onto an arrow the user never touched.
    bool send_transition_edit(CommandPtr command, const process::TransitionDef& after,
                              const QString& done);

    // Commits the field the keyboard is in, before an edit that did not come from a click.
    //
    // Clicking a button or a row moves the keyboard focus to it, so the code field the user was
    // typing in commits on the way out. A MENU ENTRY AND A KEYBOARD SHORTCUT DO NOT: `Insert`
    // pressed in the middle of typing an executive used to add a state, refill the panel from
    // the document, and the typing was gone - never committed and never seen again. Every
    // action-driven edit calls this first, which makes the keyboard path do what the pointer
    // path already did. `sim/docs/ui-process.md` section 8.7.
    void commit_focused_field();
    // Every open window, re-read from the document: the text where the window holds nothing
    // uncommitted, the orphan banner where the block it is open on has gone, and the transition
    // fingerprint where the arrow is still there under a new name.
    void refresh_code_windows();
    // What the last compile said, handed to the diagram and to every open window.
    void spread_diagnostics();
    // The block reference for the current selection, or nothing when the selection is not the
    // kind of thing that block belongs to.
    std::optional<CodeBlockRef> ref_for(CodeBlock block) const;
    const model::ProcessModel* current() const;
    std::string free_state_name() const;

    std::string pm_;
    // The transition the panel is loaded for, and what it looked like. The index is the only
    // handle the command set offers; the fingerprint is how this editor notices that the index
    // now points at a different transition - after an undo of a reorder, say - and lets go
    // rather than editing a program the user is not looking at.
    std::size_t panel_transition_ = 0;
    std::string panel_fingerprint_;
    // The state the panel is loaded for, and WHETHER it is loaded for one. The two are separate
    // because an empty name is a legal state name in the format - `ui::check_name` will not make
    // one, but a table another tool wrote can hold one, and the diagram draws it and a click
    // selects it. Reading "no state" out of an empty `panel_state_` made that state's fields
    // commit nothing, silently, so the panel went on showing text the document did not hold.
    std::string panel_state_;
    bool panel_has_state_ = false;
    // True while the panels are being filled from the document. Every commit path checks it: a
    // widget that loses its focus BECAUSE the panel is being rebuilt must not submit a command,
    // which is the rule about never submitting from `document_changed`.
    bool loading_ = false;
    // What the last `send` was answered. Kept so that one refusal whose generic words are not
    // the reason - `InUse` for the state the machine starts in - can be explained in the status
    // line without every caller having to care about the error code.
    EditError last_error_ = EditError::Ok;

    FsmDiagram* diagram_ = nullptr;
    QComboBox* chooser_ = nullptr;
    QLabel* banner_ = nullptr;
    QLabel* status_ = nullptr;
    QGroupBox* state_box_ = nullptr;
    QGroupBox* trans_box_ = nullptr;
    QLineEdit* name_ = nullptr;
    QCheckBox* forced_ = nullptr;
    QPushButton* initial_ = nullptr;
    QLabel* forced_note_ = nullptr;
    CodeEdit* enter_ = nullptr;
    CodeEdit* exit_ = nullptr;
    QLabel* trans_header_ = nullptr;
    CodeEdit* condition_ = nullptr;
    CodeEdit* executive_ = nullptr;
    QLabel* condition_note_ = nullptr;
    QListWidget* order_ = nullptr;
    QPushButton* earlier_ = nullptr;
    QPushButton* later_ = nullptr;
    QListWidget* warnings_ = nullptr;
    QList<QAction*> actions_;
    // The windows open on this model's blocks. Held by pointer and PARENTED to this editor, so
    // they go when it does; removed from the list by `on_code_window_closed` before the window
    // deletes itself, which is the order that keeps `document_changed` off a dead pointer.
    QList<CodeWindow*> windows_;
    DiagnosticSet diagnostics_;
    std::string diagnostics_pm_;
};

}  // namespace netlab::ui::proc
