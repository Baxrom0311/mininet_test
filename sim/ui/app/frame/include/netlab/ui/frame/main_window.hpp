// The window every editor plugs into: one open document, its editors as tabs, File and Edit,
// the attribute inspector in a dock, and the validator's verdict in the status area.
//
// The window owns the menus and the history. An editor contributes actions and reports a
// selection; it never calls undo, never saves, and never learns where the file is.
#pragma once

#include <QMainWindow>
#include <QString>
#include <cstdint>
#include <functional>
#include <optional>
#include <vector>

#include "netlab/ui/frame/editor.hpp"
#include "netlab/ui/frame/host.hpp"
#include "netlab/ui/frame/inspector.hpp"

class QAction;
class QCloseEvent;
class QLabel;
class QMenu;
class QTabWidget;

namespace netlab::ui::frame {

// What the user said when asked about unsaved work.
enum class SaveAnswer : std::uint8_t { Save = 0, Discard, Cancel };

class MainWindow final : public QMainWindow {
    Q_OBJECT

public:
    // `host` must outlive the window. Construct it first; see host.hpp for why.
    explicit MainWindow(FrameHost& host, QWidget* parent = nullptr);
    ~MainWindow() override;

    // --- editors -------------------------------------------------------------------------

    // Takes ownership (the tab widget becomes the parent). The editor's actions join the menu
    // bar under its own menu, shown while its tab is current, and its selection drives the
    // inspector while its tab is current.
    void add_editor(Editor* editor);
    int editor_count() const;
    Editor* editor_at(int index) const;
    Editor* current_editor() const;
    void show_editor(int index);

    AttributeInspector* inspector() const { return inspector_; }

    // --- the actions ---------------------------------------------------------------------
    //
    // Every one of these has a stable objectName, so a test (or a later keyboard-shortcut
    // editor) can find it with findChild<QAction*>("file.save") and trigger it. The enum is
    // here so that the frame's own code does not go through strings.
    enum class Action : std::uint8_t {
        New = 0,   // "file.new"
        Open,      // "file.open"
        Save,      // "file.save"
        SaveAs,    // "file.save_as"
        Quit,      // "file.quit"
        Undo,      // "edit.undo"
        Redo,      // "edit.redo"
    };
    QAction* action(Action a) const;

    // --- the three questions a window has to ask, and how a headless test answers them ----
    //
    // A modal dialog cannot be answered by a test, so each one is a function the frame calls
    // and a test replaces. The defaults are the real dialogs.
    using PathChooser = std::function<std::optional<QString>(const QString& suggested)>;
    using SavePrompt = std::function<SaveAnswer(const QString& document)>;
    using ErrorReporter = std::function<void(const QString& message)>;

    void set_open_chooser(PathChooser c) { open_chooser_ = std::move(c); }
    void set_save_chooser(PathChooser c) { save_chooser_ = std::move(c); }
    void set_save_prompt(SavePrompt p) { save_prompt_ = std::move(p); }
    void set_error_reporter(ErrorReporter r) { error_reporter_ = std::move(r); }
    // Puts all four back to the real dialogs. `main()` uses it: a file named on the command line
    // that cannot be opened is a command-line failure, reported on stderr, because a modal
    // dialog raised before the window is up is one nobody can click - and under an offscreen
    // platform it is one nobody can click at all.
    void use_dialogs();

    // --- what the window shows, for a test that wants to read it rather than look at it ---

    // The status area's one line: empty-ish when the model is valid, the validator's complaint
    // and the object it names when it is not. It is a label and never a dialog, because a tool
    // that interrupts you while you are halfway through building a network is a tool you stop
    // using - a model is ALLOWED to be invalid while it is being built.
    QString validity_text() const;

    // --- operations, which the actions go through ------------------------------------------

    bool do_new();
    bool do_open();
    bool do_open_path(const QString& path);
    bool do_save();
    bool do_save_as();
    bool do_save_to(const QString& path);
    // False means the user said Cancel: the caller must abandon whatever it was doing.
    bool confirm_discard();

protected:
    void closeEvent(QCloseEvent* event) override;

private:
    void build_menus();
    void on_document_changed(ChangeScope scope);
    void on_tab_changed(int index);
    void on_editor_selection(Editor* editor, const Selection& s);
    void refresh_actions();
    void update_title();
    void report_error(const QString& message);
    QString document_name() const;

    FrameHost& host_;
    QTabWidget* tabs_ = nullptr;
    AttributeInspector* inspector_ = nullptr;
    QLabel* validity_label_ = nullptr;
    QLabel* modified_label_ = nullptr;
    std::vector<QAction*> actions_;
    // One menu per editor, created when the editor is added and shown only while its tab is
    // current. An editor is one directory's work: it must not have to edit a shared menu.
    std::vector<QMenu*> editor_menus_;
    std::vector<Editor*> editors_;

    PathChooser open_chooser_;
    PathChooser save_chooser_;
    SavePrompt save_prompt_;
    ErrorReporter error_reporter_;
};

}  // namespace netlab::ui::frame
