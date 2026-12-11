#include "netlab/ui/frame/main_window.hpp"

#include <QAction>
#include <QCloseEvent>
#include <QDockWidget>
#include <QFileDialog>
#include <QFileInfo>
#include <QKeySequence>
#include <QLabel>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QStatusBar>
#include <QTabWidget>
#include <utility>

namespace netlab::ui::frame {
namespace {

constexpr const char* kFileFilter = "NetLab model (*.nlm);;All files (*)";

QString kind_word(Selection::Kind k) {
    switch (k) {
        case Selection::Kind::Node: return QStringLiteral("node");
        case Selection::Kind::Link: return QStringLiteral("link");
        case Selection::Kind::Subnet: return QStringLiteral("subnet");
        case Selection::Kind::Module: return QStringLiteral("module");
        case Selection::Kind::State: return QStringLiteral("state");
        case Selection::Kind::Field: return QStringLiteral("field");
        case Selection::Kind::None: break;
    }
    return QStringLiteral("object");
}

}  // namespace

MainWindow::MainWindow(FrameHost& host, QWidget* parent) : QMainWindow(parent), host_(host) {
    setObjectName(QStringLiteral("frame.window"));

    tabs_ = new QTabWidget(this);
    tabs_->setObjectName(QStringLiteral("frame.tabs"));
    tabs_->setDocumentMode(true);
    setCentralWidget(tabs_);
    connect(tabs_, &QTabWidget::currentChanged, this,
            [this](int index) { on_tab_changed(index); });

    inspector_ = new AttributeInspector(host_, this);
    auto* dock = new QDockWidget(QStringLiteral("Attributes"), this);
    dock->setObjectName(QStringLiteral("frame.inspector_dock"));
    dock->setWidget(inspector_);
    addDockWidget(Qt::RightDockWidgetArea, dock);

    validity_label_ = new QLabel(this);
    validity_label_->setObjectName(QStringLiteral("frame.validity"));
    modified_label_ = new QLabel(this);
    modified_label_->setObjectName(QStringLiteral("frame.file"));
    statusBar()->addWidget(validity_label_, 1);
    statusBar()->addPermanentWidget(modified_label_);

    build_menus();

    use_dialogs();

    host_.set_observer([this](ChangeScope scope) { on_document_changed(scope); });
    on_document_changed(ChangeScope::Reloaded);
}

// The defaults are the real dialogs. A headless test replaces all four; nothing in the frame
// calls a modal dialog by any other route, which is what makes the window drivable at all.
void MainWindow::use_dialogs() {
    open_chooser_ = [this](const QString& suggested) -> std::optional<QString> {
        const QString p = QFileDialog::getOpenFileName(this, QStringLiteral("Open model"),
                                                       suggested, QLatin1String(kFileFilter));
        if (p.isEmpty()) return std::nullopt;
        return p;
    };
    save_chooser_ = [this](const QString& suggested) -> std::optional<QString> {
        const QString p = QFileDialog::getSaveFileName(this, QStringLiteral("Save model as"),
                                                       suggested, QLatin1String(kFileFilter));
        if (p.isEmpty()) return std::nullopt;
        return p;
    };
    save_prompt_ = [this](const QString& name) {
        const QMessageBox::StandardButton b = QMessageBox::question(
            this, QStringLiteral("Unsaved changes"),
            QStringLiteral("'%1' has changes that are not saved.").arg(name),
            QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Save);
        if (b == QMessageBox::Save) return SaveAnswer::Save;
        if (b == QMessageBox::Discard) return SaveAnswer::Discard;
        return SaveAnswer::Cancel;
    };
    error_reporter_ = [this](const QString& message) {
        QMessageBox::warning(this, QStringLiteral("NetLab"), message);
    };
}

MainWindow::~MainWindow() {
    // The host outlives the window (see host.hpp), so the observer it holds must not outlive the
    // window it points at.
    host_.set_observer(nullptr);
}

void MainWindow::build_menus() {
    struct Spec {
        Action id;
        const char* object_name;
        const char* text;
        QKeySequence::StandardKey key;
    };
    static constexpr Spec kFile[] = {
        {Action::New, "file.new", "&New", QKeySequence::New},
        {Action::Open, "file.open", "&Open...", QKeySequence::Open},
        {Action::Save, "file.save", "&Save", QKeySequence::Save},
        {Action::SaveAs, "file.save_as", "Save &As...", QKeySequence::SaveAs},
        {Action::Quit, "file.quit", "&Quit", QKeySequence::Quit},
    };
    static constexpr Spec kEdit[] = {
        {Action::Undo, "edit.undo", "Undo", QKeySequence::Undo},
        {Action::Redo, "edit.redo", "Redo", QKeySequence::Redo},
    };

    actions_.assign(static_cast<std::size_t>(Action::Redo) + 1, nullptr);
    auto make = [this](const Spec& s) {
        auto* a = new QAction(QLatin1String(s.text), this);
        a->setObjectName(QLatin1String(s.object_name));
        a->setShortcut(QKeySequence(s.key));
        actions_[static_cast<std::size_t>(s.id)] = a;
        return a;
    };

    QMenu* file = menuBar()->addMenu(QStringLiteral("&File"));
    file->setObjectName(QStringLiteral("menu.file"));
    for (const Spec& s : kFile) {
        if (s.id == Action::Quit) file->addSeparator();
        file->addAction(make(s));
    }
    QMenu* edit = menuBar()->addMenu(QStringLiteral("&Edit"));
    edit->setObjectName(QStringLiteral("menu.edit"));
    for (const Spec& s : kEdit) edit->addAction(make(s));

    connect(action(Action::New), &QAction::triggered, this, [this] { do_new(); });
    connect(action(Action::Open), &QAction::triggered, this, [this] { do_open(); });
    connect(action(Action::Save), &QAction::triggered, this, [this] { do_save(); });
    connect(action(Action::SaveAs), &QAction::triggered, this, [this] { do_save_as(); });
    connect(action(Action::Quit), &QAction::triggered, this, [this] { close(); });
    connect(action(Action::Undo), &QAction::triggered, this, [this] { host_.undo(); });
    connect(action(Action::Redo), &QAction::triggered, this, [this] { host_.redo(); });
}

QAction* MainWindow::action(Action a) const {
    const auto i = static_cast<std::size_t>(a);
    return i < actions_.size() ? actions_[i] : nullptr;
}

void MainWindow::add_editor(Editor* editor) {
    if (editor == nullptr) return;
    editors_.push_back(editor);
    const int index = tabs_->addTab(editor, editor->tab_title());

    QMenu* menu = nullptr;
    const QList<QAction*> contributed = editor->menu_actions();
    if (!contributed.isEmpty()) {
        menu = menuBar()->addMenu(editor->menu_title());
        menu->addActions(contributed);
        menu->menuAction()->setVisible(false);
    }
    editor_menus_.push_back(menu);

    connect(editor, &Editor::selection_changed, this,
            [this, editor](const Selection& s) { on_editor_selection(editor, s); });

    editor->document_changed(ChangeScope::Reloaded);
    if (tabs_->count() == 1) on_tab_changed(index);
}

int MainWindow::editor_count() const { return static_cast<int>(editors_.size()); }

Editor* MainWindow::editor_at(int index) const {
    if (index < 0 || index >= editor_count()) return nullptr;
    return editors_[static_cast<std::size_t>(index)];
}

Editor* MainWindow::current_editor() const { return editor_at(tabs_->currentIndex()); }

void MainWindow::show_editor(int index) { tabs_->setCurrentIndex(index); }

void MainWindow::on_tab_changed(int index) {
    for (std::size_t i = 0; i < editor_menus_.size(); ++i) {
        if (editor_menus_[i] == nullptr) continue;
        editor_menus_[i]->menuAction()->setVisible(static_cast<int>(i) == index);
    }
    Editor* e = editor_at(index);
    inspector_->set_target(e == nullptr ? Selection{} : e->selection());
}

void MainWindow::on_editor_selection(Editor* editor, const Selection& s) {
    // A selection in a tab the user is not looking at does not move the shared inspector.
    if (editor != current_editor()) return;
    inspector_->set_target(s);
}

void MainWindow::on_document_changed(ChangeScope scope) {
    if (scope == ChangeScope::Reloaded) {
        // Every name in the old document is meaningless now, the selection included - and it is
        // dropped BEFORE the editors are told, for two reasons. An editor that keeps its
        // selection across a rebuild (the outline does, because an edit must not move it) would
        // otherwise carry a name from the closed document into the new one and re-select whatever
        // now answers to it. And `report_selection` suppresses a selection it believes is
        // unchanged, so that editor would then emit nothing when the user clicked that same row:
        // the object would be highlighted in the view with the sheet refusing to show it.
        for (Editor* e : editors_) e->forget_selection();
        inspector_->set_target(Selection{});
    }
    for (Editor* e : editors_) e->document_changed(scope);
    // A selection reported while rebuilding has already moved the inspector through
    // `on_editor_selection`; this only re-reads the values of a sheet that is still standing.
    if (scope != ChangeScope::Reloaded) inspector_->refresh();
    refresh_actions();
    update_title();

    const Validity& v = host_.validity();
    if (v.valid) {
        validity_label_->setText(QStringLiteral("Model valid"));
        validity_label_->setToolTip(QString());
        validity_label_->setStyleSheet(QString());
    } else {
        // The validator's path is positional ("nodes[2].x"), which is the wrong thing to show a
        // user: they named the node. When it resolves, the object's own name is shown, and the
        // path stays in the tooltip, where the person debugging the document wants it.
        const Selection object = object_at_path(host_.model(), v.object);
        QString where;
        if (!object.empty()) {
            where = QStringLiteral(" at %1 '%2'")
                        .arg(kind_word(object.kind), QString::fromStdString(object.object));
        } else if (!v.object.empty()) {
            where = QStringLiteral(" at %1").arg(QString::fromStdString(v.object));
        }
        validity_label_->setText(
            QStringLiteral("Invalid: %1%2").arg(QString::fromStdString(v.message), where));
        validity_label_->setToolTip(QString::fromStdString(v.object));
        validity_label_->setStyleSheet(QStringLiteral("color: #a0410a;"));
    }
    const QString path = QString::fromStdString(host_.document().path());
    modified_label_->setText(path.isEmpty() ? QStringLiteral("not saved yet") : path);
}

void MainWindow::refresh_actions() {
    const Document& doc = host_.document();
    QAction* undo = action(Action::Undo);
    QAction* redo = action(Action::Redo);
    undo->setEnabled(doc.can_undo());
    redo->setEnabled(doc.can_redo());
    // The text is the command's own description, so the menu says what it will take back:
    // "Undo delete node_4".
    undo->setText(doc.can_undo()
                      ? QStringLiteral("Undo %1").arg(QString::fromStdString(doc.undo_text()))
                      : QStringLiteral("Undo"));
    redo->setText(doc.can_redo()
                      ? QStringLiteral("Redo %1").arg(QString::fromStdString(doc.redo_text()))
                      : QStringLiteral("Redo"));
}

QString MainWindow::document_name() const {
    const Document& doc = host_.document();
    if (!doc.path().empty()) return QFileInfo(QString::fromStdString(doc.path())).fileName();
    if (!doc.model().name.empty()) return QString::fromStdString(doc.model().name);
    return QStringLiteral("untitled");
}

void MainWindow::update_title() {
    setWindowTitle(QStringLiteral("%1%2 - NetLab")
                       .arg(host_.document().modified() ? QStringLiteral("*") : QString(),
                            document_name()));
}

QString MainWindow::validity_text() const { return validity_label_->text(); }

void MainWindow::report_error(const QString& message) {
    if (error_reporter_) error_reporter_(message);
}

bool MainWindow::confirm_discard() {
    if (!host_.document().modified()) return true;
    if (!save_prompt_) return true;
    switch (save_prompt_(document_name())) {
        case SaveAnswer::Save: return do_save();
        case SaveAnswer::Discard: return true;
        case SaveAnswer::Cancel: return false;
    }
    return false;
}

bool MainWindow::do_new() {
    if (!confirm_discard()) return false;
    host_.reset(new_document());
    return true;
}

bool MainWindow::do_open() {
    if (!confirm_discard()) return false;
    if (!open_chooser_) return false;
    const std::optional<QString> path = open_chooser_(QString::fromStdString(host_.document().path()));
    if (!path.has_value()) return false;
    return do_open_path(*path);
}

bool MainWindow::do_open_path(const QString& path) {
    std::expected<Document, model::Error> doc = Document::open(path.toStdString());
    if (!doc.has_value()) {
        report_error(QStringLiteral("%1 could not be opened: %2")
                         .arg(path, QString::fromStdString(doc.error().to_string())));
        return false;
    }
    host_.reset(std::move(*doc));
    return true;
}

bool MainWindow::do_save() {
    if (host_.document().path().empty()) return do_save_as();
    const std::expected<void, model::Error> r = host_.save();
    if (!r.has_value()) {
        report_error(QStringLiteral("Not saved: %1")
                         .arg(QString::fromStdString(r.error().to_string())));
        return false;
    }
    return true;
}

bool MainWindow::do_save_as() {
    if (!save_chooser_) return false;
    const std::optional<QString> path = save_chooser_(QString::fromStdString(host_.document().path()));
    if (!path.has_value()) return false;
    return do_save_to(*path);
}

bool MainWindow::do_save_to(const QString& path) {
    const std::expected<void, model::Error> r = host_.save_as(path.toStdString());
    if (!r.has_value()) {
        report_error(QStringLiteral("Not saved: %1")
                         .arg(QString::fromStdString(r.error().to_string())));
        return false;
    }
    return true;
}

void MainWindow::closeEvent(QCloseEvent* event) {
    if (confirm_discard()) {
        event->accept();
    } else {
        event->ignore();
    }
}

}  // namespace netlab::ui::frame
