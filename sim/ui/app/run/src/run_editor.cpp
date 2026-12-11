#include "netlab/ui/run/run_editor.hpp"

#include <QAction>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QVBoxLayout>
#include <filesystem>
#include <utility>

namespace netlab::ui::run {

RunEditor::RunEditor(DocumentHost& host, DocumentFile file, QWidget* parent)
    : Editor(host, parent), file_(std::move(file)), controller_(this) {
    setObjectName(QStringLiteral("editor.run"));

    auto* column = new QVBoxLayout(this);
    auto* top = new QHBoxLayout;
    auto* start = new QPushButton(QStringLiteral("Run a scenario..."), this);
    start->setObjectName(QStringLiteral("run.open_dialog"));
    auto* open = new QPushButton(QStringLiteral("Open results..."), this);
    open->setObjectName(QStringLiteral("run.open_results_button"));
    banner_ = new QLabel(this);
    banner_->setObjectName(QStringLiteral("run.banner"));
    banner_->setWordWrap(true);
    top->addWidget(start);
    top->addWidget(open);
    top->addWidget(banner_, 1);
    column->addLayout(top);

    results_ = new ResultsView(this);
    column->addWidget(results_, 1);

    // The dialog is a window of its own (no layout parent), owned by this editor so that it goes
    // when the tab does. It is built now and shown later.
    dialog_ = new RunDialog(host, controller_, file_, this);
    dialog_->setWindowFlag(Qt::Window);
    dialog_->hide();

    run_action_ = new QAction(QStringLiteral("Run a scenario..."), this);
    run_action_->setObjectName(QStringLiteral("run.show_dialog"));
    open_action_ = new QAction(QStringLiteral("Open results..."), this);
    open_action_->setObjectName(QStringLiteral("run.open_results"));

    results_chooser_ = [this](const QString& suggested) -> std::optional<QString> {
        const QString chosen = QFileDialog::getExistingDirectory(
            this, QStringLiteral("Open a results run directory"), suggested);
        if (chosen.isEmpty()) return std::nullopt;
        return chosen;
    };

    connect(run_action_, &QAction::triggered, this, &RunEditor::show_dialog);
    connect(open_action_, &QAction::triggered, this, &RunEditor::open_results);
    connect(start, &QPushButton::clicked, this, &RunEditor::show_dialog);
    connect(open, &QPushButton::clicked, this, &RunEditor::open_results);
    connect(dialog_, &RunDialog::run_finished, this, &RunEditor::on_run_finished);

    banner_->setText(banner());
}

// See the comment on the declaration: the dialog's destructor talks to the controller, and Qt
// would otherwise run it after the controller has gone.
RunEditor::~RunEditor() {
    delete dialog_;
    dialog_ = nullptr;
}

QList<QAction*> RunEditor::menu_actions() const { return {run_action_, open_action_}; }

QString RunEditor::banner() const {
    if (controller_.state() == ui::RunState::Idle) {
        return QStringLiteral("No run yet. `Run a scenario...` starts one; `Open results...` reads "
                              "a run directory the simulator wrote earlier.");
    }
    return controller_.status_line();
}

void RunEditor::document_changed(ChangeScope scope) {
    // The dialog is the only thing here that reads the model; the results viewer shows a file.
    dialog_->document_changed(scope);
    if (scope == ChangeScope::Reloaded) {
        // A different document. Whatever run directory is open belongs to the document that was
        // just closed, and the numbers in it are not this document's - leaving them on screen
        // under a new document's name is the one thing a results viewer must not do.
        results_->close_run();
        // A run that is still going belongs to the document that was just closed. It is not
        // stopped - it is a run of a file, and that file is still on disk - but it must not be
        // opened in the viewer when it ends either, because closing the viewer now and then
        // filling it with the closed document's numbers a minute later is the same defect with a
        // delay on it.
        if (controller_.busy()) run_outlived_document_ = true;
        banner_->setText(banner());
    }
    // No command is submitted from here, and nothing else is rebuilt: the results viewer's
    // contents do not depend on the document at all (ui-frame.md 3.1).
}

void RunEditor::show_dialog() {
    dialog_->show();
    dialog_->raise();
    dialog_->activateWindow();
}

void RunEditor::open_results() {
    const QString suggested = controller_.out_dir().isEmpty() ? results_->run_dir() : controller_.out_dir();
    const std::optional<QString> chosen = results_chooser_(suggested);
    if (!chosen) return;
    results_->open(*chosen);
    results_->show_first_series();
    banner_->setText(results_->message());
}

void RunEditor::on_run_finished() {
    banner_->setText(banner());
    const QString dir = controller_.out_dir();
    if (run_outlived_document_) {
        run_outlived_document_ = false;
        banner_->setText(banner() +
                         QStringLiteral("  It was a run of the document that has since been "
                                        "closed, so its results are not shown here: %1.")
                             .arg(dir.isEmpty() ? QStringLiteral("none were written") : dir));
        return;
    }
    if (dir.isEmpty()) {
        banner_->setText(banner() + QStringLiteral("  The run was asked not to write results."));
        return;
    }
    std::error_code ec;
    if (!std::filesystem::exists(std::filesystem::path(dir.toStdString()), ec)) {
        banner_->setText(banner() + QStringLiteral("  No results directory at %1.").arg(dir));
        return;
    }
    // A cancelled or failed run is opened too, deliberately: a run that stopped halfway has
    // written whatever it got to, the reader reports a damaged tail rather than refusing, and a
    // run that failed is the one a user most wants to look at.
    if (!results_->open(dir)) {
        banner_->setText(banner() + QStringLiteral("  ") + results_->message());
        return;
    }
    results_->show_first_series();
    banner_->setText(banner() + QStringLiteral("  ") + results_->message());
}

}  // namespace netlab::ui::run
