// The run dialog: choose a scenario, say what the run needs, start it, watch it, stop it.
//
// Three decisions this class is built on, each defended where it is implemented and written up
// in sim/docs/ui-run.md:
//
// 1. IT DOES NOT BLOCK. It is a non-modal window with a `QTimer`, not `QDialog::exec()`, because
//    a simulation runs for minutes and an interface that cannot be used while it does is an
//    interface that gets one run at a time. `RunProcess::poll()` never blocks, which is what
//    makes that possible without a thread.
// 2. IT EDITS THE SCENARIO, THROUGH COMMANDS. The seed, the duration, the overrides and the
//    statistic selections are fields of `model::Scenario`, so changing them is
//    `ui::SetScenarioSeed`, `ui::SetScenarioDuration`, `ui::AddOverride`, `ui::DeleteOverride`
//    and `ui::SetStatSelection` submitted through `DocumentHost` - undoable, validated, and
//    saved with the document. There is no second copy of "what the run will use" anywhere in
//    this class. The two things that are NOT scenario fields are the thread count and where the
//    results go: neither is a property of the experiment, and the format has nowhere to put
//    them.
// 3. THE DOCUMENT IS SAVED FIRST. `netlab run` reads a FILE. A run of a document whose file is
//    out of date would report numbers for a network the user is not looking at, so Run saves
//    first (through the frame's own save path) and does not start if that does not happen.
#pragma once

#include <QDialog>
#include <QString>
#include <cstddef>
#include <optional>
#include <string>
#include <vector>

#include "netlab/model/model.hpp"
#include "netlab/ui/frame/host.hpp"
#include "netlab/ui/run/document_file.hpp"
#include "netlab/ui/run/run_controller.hpp"
#include "netlab/ui/run_driver.hpp"

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QProgressBar;
class QPushButton;
class QSpinBox;
class QTableWidget;
class QTableWidgetItem;

namespace netlab::ui::run {

// Where the simulator is. `RunProcess` uses `posix_spawn`, which does NOT search `PATH`, so this
// has to end in a real path or the run cannot start:
//
//   1. `$NETLAB_SIM_EXE`, which is how a test and a packaged build both say it outright;
//   2. `netlab` beside the running executable, which is where an installed pair of binaries is;
//   3. `netlab` on `PATH`, resolved to its absolute path here rather than left to the spawn;
//   4. the place a development build puts it, relative to `sim/ui/app/<editor>/`.
//
// Empty when none of them is there, and the dialog then says so with the field open for typing
// rather than failing at the moment the user presses Run.
QString default_simulator_path();

class RunDialog final : public QDialog {
    Q_OBJECT

public:
    // `host` and `controller` must outlive the dialog; the run editor owns both.
    RunDialog(frame::DocumentHost& host, RunController& controller, DocumentFile file,
              QWidget* parent = nullptr);
    // Not defaulted, and not decoration: see the comment on it in run_dialog.cpp. `~QDialog`
    // hides the window, which moves the keyboard focus out of whatever line edit had it, which
    // emits `editingFinished` - at a slot of a class whose derived part has already gone.
    ~RunDialog() override;

    // The document moved under the dialog: re-read the scenario list and the fields. Called by
    // the editor from its own `document_changed`, which is also why nothing here submits a
    // command from inside this function.
    void document_changed(frame::ChangeScope scope);

    // --- what a test drives, and what the editor asks -------------------------------------

    // The scenario the dialog is set to, or "" when the document has none.
    QString scenario() const;
    bool select_scenario(const QString& name);
    // The argument vector the Run button would hand to `posix_spawn`, which is also what the
    // dialog shows the user. Built from the dialog's fields and the chosen scenario.
    ui::RunRequest request() const;
    // One line about the last thing that happened: a refused edit, a save that did not happen,
    // a run that could not start, or how the run ended.
    QString status() const;
    // Starts the run, saving the document first if it needs it. False when nothing started, and
    // `status()` then says why. This is what the Run button does; a test may call it, but the
    // tests that matter post a click.
    bool start_run();

    QPushButton* run_button() const { return run_; }
    QPushButton* cancel_button() const { return cancel_; }
    QLineEdit* seed_field() const { return seed_; }
    QLineEdit* duration_field() const { return duration_; }
    QLineEdit* out_dir_field() const { return out_dir_; }
    QLineEdit* simulator_field() const { return simulator_; }
    QComboBox* scenario_box() const { return scenarios_; }
    QTableWidget* statistics_table() const { return statistics_; }
    QTableWidget* overrides_table() const { return overrides_; }
    QProgressBar* progress_bar() const { return progress_; }
    QPlainTextEdit* transcript() const { return transcript_; }

Q_SIGNALS:
    // A run started from this dialog has ended. The editor opens the results on it.
    void run_finished();

private:
    const model::Scenario* current_scenario() const;
    void rebuild();              // the whole dialog from the document
    void rebuild_fields();       // seed, duration, out dir
    void rebuild_statistics();   // the statistic selection table
    void fill_statistic_row(int row, const model::StatSelection& sel);
    void rebuild_overrides();    // the override table
    void rebuild_override_targets();  // the nodes and links a new override can name
    void refresh_command();      // the argument vector the user is shown
    void refresh_run_state();    // what the buttons and the progress bar say
    void refresh_attributes();   // the attributes the chosen override target offers

    void commit_seed();
    void commit_duration();
    void on_statistic_item_changed(QTableWidgetItem* item);
    void on_statistic_mode_changed(const QString& scope, const QString& name, int chosen);
    void on_add_scenario();
    void on_delete_scenario();
    void on_add_statistic();
    void on_remove_statistic();
    void on_add_override();
    void on_remove_override();
    void on_cancel_clicked();
    void on_progressed();
    void on_finished();

    // Reports an edit that the command refused. A refused command changes nothing and notifies
    // nobody (ui-frame.md 2), so the dialog has to put itself back from the model and say so.
    void say(const QString& message);
    bool submit_and_report(ui::CommandPtr command, const QString& what);
    // Says what was refused AND puts the dialog back from the model, which is the half a view
    // forgets: no notification is sent for a refused edit, so a check box the user has already
    // ticked stays ticked over a document that refused it.
    void report_refusal(EditError e, const QString& what);
    QString suggested_out_dir() const;

    frame::DocumentHost& host_;
    RunController& controller_;
    DocumentFile file_;
    std::string scenario_name_;  // a NAME, never an index: a command can move or remove one
    bool loading_ = false;       // true while the widgets are being filled from the model
    // The results directory this dialog last SUGGESTED, so that a suggestion which has gone
    // stale (another scenario, another document) can be replaced while a path the user typed is
    // left alone. The field cannot say where its own text came from.
    QString suggested_shown_;

    QComboBox* scenarios_ = nullptr;
    QLabel* description_ = nullptr;
    QLineEdit* new_scenario_ = nullptr;
    QLineEdit* seed_ = nullptr;
    QLineEdit* duration_ = nullptr;
    QSpinBox* threads_ = nullptr;
    QLineEdit* simulator_ = nullptr;
    QLineEdit* out_dir_ = nullptr;
    QCheckBox* force_ = nullptr;
    QTableWidget* statistics_ = nullptr;
    QLineEdit* stat_scope_ = nullptr;
    QLineEdit* stat_name_ = nullptr;
    QTableWidget* overrides_ = nullptr;
    QComboBox* override_target_ = nullptr;
    QComboBox* override_attr_ = nullptr;
    QLineEdit* override_value_ = nullptr;
    QPlainTextEdit* command_ = nullptr;
    QProgressBar* progress_ = nullptr;
    QLabel* run_state_ = nullptr;
    QLabel* status_ = nullptr;
    QPlainTextEdit* transcript_ = nullptr;
    QPushButton* run_ = nullptr;
    QPushButton* cancel_ = nullptr;
    QPushButton* close_ = nullptr;
    // How much of the run's transcript is already on screen, and how much of it the run has
    // thrown away out of its middle. Both are needed to append the new part instead of setting
    // four megabytes of text into a widget every tenth of a second.
    std::size_t shown_ = 0;
    std::size_t elided_seen_ = 0;
    // WHAT THE TWO BIG WIDGETS WERE LAST BUILT FROM, so that a notification that would produce
    // the same table does not produce it again.
    //
    // This is not an optimisation of a corner: the frame calls `document_changed` on every
    // editor after EVERY accepted edit (ui-frame.md 3.1), and a campus scenario that records a
    // statistic on every node has a couple of thousand rows, each with a combo box in it. Built
    // afresh each time, one drag step of a node somewhere else in the document cost 614 ms in
    // the development build - measured in tests/test_cost.cpp, which is also what holds this
    // cache honest: the figures there are a ratio against a small document.
    //
    // They are COPIES of what the model said, not pointers into it: the model is allowed to
    // move under this dialog at any time (ui-frame.md 2).
    std::vector<model::StatSelection> shown_statistics_;
    std::string shown_statistics_scenario_;
    // One entry per node and then one per link, in the model's own order, holding exactly the
    // combo's item data ("n:<name>" / "l:<name>").
    std::vector<std::string> shown_targets_;
    // The target the attribute combo was filled for, and the overridable attribute names it
    // holds, in order. Same reason, for the schema dimension.
    std::string shown_attrs_target_;
    std::vector<std::string> shown_attrs_;
};

}  // namespace netlab::ui::run
