// The run editor: the tab that owns a run and shows what came out of it.
//
// It is the frame's `Editor` (sim/docs/ui-frame.md 3) and it holds the three pieces of this
// library together:
//
//   * the RUN CONTROLLER, which owns the child process. It lives here, not in the dialog, so
//     that closing the dialog closes a window and not a simulation.
//   * the RUN DIALOG, a non-modal window this editor creates once and shows on demand.
//   * the RESULTS VIEWER, which is the tab's own body: after a run ends, this editor opens what
//     the run wrote in it, so that "edit, run, look at what came out" is one loop and not three
//     separate operations with a file manager in between.
//
// It submits commands (through the dialog) and reads the model; it never writes one. What it
// needs that `DocumentHost` does not offer - the document's path, its modified flag and a way to
// save it - is injected as a `DocumentFile`, for the reasons in document_file.hpp.
#pragma once

#include <QList>
#include <QString>
#include <functional>
#include <optional>

#include "netlab/ui/frame/editor.hpp"
#include "netlab/ui/run/document_file.hpp"
#include "netlab/ui/run/results_view.hpp"
#include "netlab/ui/run/run_controller.hpp"
#include "netlab/ui/run/run_dialog.hpp"

class QAction;
class QLabel;

namespace netlab::ui::run {

using frame::ChangeScope;
using frame::DocumentHost;
using frame::Editor;

class RunEditor final : public Editor {
    Q_OBJECT

public:
    explicit RunEditor(DocumentHost& host, DocumentFile file = DocumentFile{},
                       QWidget* parent = nullptr);
    // A destructor with a body, and it is a lifetime fix rather than tidiness. `controller_` is
    // a MEMBER and the dialog is a Qt CHILD, so Qt deletes the dialog in `~QObject` - after
    // every member of this class has gone. `~RunDialog` has a body of its own that drops its
    // connections to the controller, and left to Qt's order that body runs against a
    // `RunController` whose `QObjectPrivate` has already been freed. Deleting the dialog here
    // puts the two back in the order each of them was written for.
    //
    // ASan does not see it: a use-after-destruction of a sub-object inside an allocation that is
    // still live is invisible to it, which is why the test for this asserts the ORDER
    // (tests/test_cost.cpp) rather than waiting for a sanitizer to complain.
    ~RunEditor() override;

    QString tab_title() const override { return QStringLiteral("Run"); }
    QString menu_title() const override { return QStringLiteral("Run"); }
    void document_changed(ChangeScope scope) override;
    QList<QAction*> menu_actions() const override;

    // The dialog is created with the editor and hidden, rather than on demand, so that what the
    // user typed into it is still there the second time they open it - and so that a test can
    // reach it without opening anything.
    RunDialog* dialog() const { return dialog_; }
    ResultsView* results() const { return results_; }
    RunController& controller() { return controller_; }

    // The question "which results directory?", as a function a headless test replaces - the same
    // shape, and for the same reason, as the frame's own choosers (ui-frame.md 5.1). The default
    // is a real `QFileDialog`.
    using PathChooser = std::function<std::optional<QString>(const QString& suggested)>;
    void set_results_chooser(PathChooser chooser) { results_chooser_ = std::move(chooser); }

    // What the tab says above the results: the last run's ending, or an invitation to start one.
    QString banner() const;

private:
    void show_dialog();
    void open_results();
    void on_run_finished();

    DocumentFile file_;
    RunController controller_;
    RunDialog* dialog_ = nullptr;
    ResultsView* results_ = nullptr;
    QLabel* banner_ = nullptr;
    QAction* run_action_ = nullptr;
    QAction* open_action_ = nullptr;
    PathChooser results_chooser_;
    // A run that was in flight when the document was replaced. It is a run of a FILE and it is
    // left alone (section 3 of sim/docs/ui-run.md), but what it writes belongs to the document
    // that was closed, so this editor must not open it in the viewer when it ends: that is the
    // one thing a results viewer must not do, and closing the viewer at the moment of the reload
    // is not enough on its own.
    bool run_outlived_document_ = false;
};

}  // namespace netlab::ui::run
