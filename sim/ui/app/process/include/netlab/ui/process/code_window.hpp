// ONE BLOCK OF AN AUTHORED PROCESS MODEL, IN ITS OWN WINDOW. Section 3.6 of
// sim/docs/model-authoring.md.
//
// Observed on the reference and reproduced here: choosing a block opens a SEPARATE window holding
// only that block's text, titled with the path to what is being edited - model, then state, then
// which block - with its own File and Edit menus, a small toolbar for undo, redo and the
// clipboard, a line-number gutter down the left, colouring that distinguishes comments, literals,
// keywords and called names, and a status bar showing which line the caret is on. The state
// diagram stays open behind it and more than one block can be open at a time.
//
// The window's shape is not decoration. A block is edited AGAINST the diagram - the author needs
// to see which state they are typing into - and the blocks of one model are edited together,
// because an enter block and the function block holding the helper it calls are one thought.
//
// WHAT THIS CLASS OWNS AND WHAT IT DOES NOT. It owns a `ui::CodeBuffer` - the text, the caret and
// the character-level undo stack, none of which ever touch the document - the widgets, the
// colours and the gutter. It owns NO rule: which gesture commits (`ui::commits_on`), what a
// commit becomes (`ui::commit_code_block`), whether the block is still there, how the text is
// lexed and where a diagnostic belongs are all Qt-free and in `sim/ui/core`, tested headlessly.
// It holds no `model::Model` of any kind, const or otherwise: it is handed text and it hands text
// back, and `ProcessEditor` is the only thing here that talks to the document.
#pragma once

#include <QMainWindow>
#include <QString>
#include <QSyntaxHighlighter>
#include <QWidget>
#include <vector>

#include <QPlainTextEdit>

#include "netlab/ui/code_block.hpp"
#include "netlab/ui/code_buffer.hpp"
#include "netlab/ui/code_lexer.hpp"
#include "netlab/ui/diagnostics.hpp"

class QAction;
class QCloseEvent;
class QLabel;
class QPaintEvent;
class QResizeEvent;

namespace netlab::ui::proc {

// The text area with a line-number gutter. A separate class from the window because the gutter
// has to be painted in the edit's own coordinates and sized from its font, and because a test
// aims at the edit rather than at the window around it.
class CodeTextEdit final : public QPlainTextEdit {
    Q_OBJECT

public:
    explicit CodeTextEdit(QWidget* parent = nullptr);
    ~CodeTextEdit() override;

    // The gutter's width in pixels, which is the digits of the largest line number plus margins.
    // Public because the gutter widget asks for it and because a test asserts that it GROWS with
    // the line count rather than being a constant that a thousand-line block overflows.
    int gutter_width() const;
    void paint_gutter(QPaintEvent* event);
    QWidget* gutter() const { return gutter_; }

    // The 1-based lines a diagnostic landed on, which are drawn as a full-width wash behind the
    // text. Lines outside the block are ignored rather than clamped: a mark on a line that is no
    // longer there would point at the wrong code.
    void set_marked_lines(std::vector<std::size_t> lines, bool errors);
    const std::vector<std::size_t>& marked_lines() const { return marked_; }

protected:
    void resizeEvent(QResizeEvent* event) override;

private:
    void refresh_marks();

    QWidget* gutter_ = nullptr;
    std::vector<std::size_t> marked_;
    bool marks_are_errors_ = true;
};

// The colouring. It asks `ui::lex_line` what a line holds and paints it; it keeps the lexer's
// end-of-line state in the text block's own user state, which is what makes a `/* */` comment
// across twenty lines cost one line's work when the twenty-first is edited.
class CodeHighlighter final : public QSyntaxHighlighter {
    Q_OBJECT

public:
    explicit CodeHighlighter(QTextDocument* document);
    ~CodeHighlighter() override;

protected:
    void highlightBlock(const QString& text) override;

private:
    // Picked from the widget's own palette rather than hard-coded, so that the colours are
    // readable in a dark theme and a light one. The choice is a lightness test on the base
    // colour and nothing cleverer: Qt Charts' palette machinery is GPLv3 and refused
    // (sim/CONTRACT.md), and a theme engine for six colours would be its own project.
    void choose_colours();

    QColor comment_, literal_, number_, keyword_, call_;
};

class CodeWindow final : public QMainWindow {
    Q_OBJECT

public:
    CodeWindow(const CodeBlockRef& ref, QWidget* parent);
    ~CodeWindow() override;

    const CodeBlockRef& ref() const { return ref_; }
    // The transition this window is open on moved, or its contents changed under it: the
    // fingerprint the commit is checked against is updated, and nothing else is.
    void set_fingerprint(const std::string& fingerprint) { ref_.fingerprint = fingerprint; }

    // --- the text ---------------------------------------------------------------------------

    // Puts the document's value in. NOT an edit: the undo history is cleared and the window is
    // not dirty afterwards. The caller must have decided that the window holds nothing
    // uncommitted - `ProcessEditor` checks `dirty()` before it refreshes a window.
    void show_text(const QString& text);
    QString text() const;
    bool dirty() const { return buffer_.dirty(); }
    // The document now holds what this window holds.
    void mark_committed();

    // --- what the editor says to it -------------------------------------------------------

    // A message in the status bar, beside the caret read-out: what a commit did, or why it was
    // refused. It stays until something replaces it, because a refusal an author did not see is
    // a refusal that did not happen.
    void say(const QString& message);
    QString message() const;
    // "Line 12, Column 5", the reference's own status bar.
    QString caret_status() const;

    // The block this window is open on is GONE - the state was deleted in the diagram behind it.
    // The window stays open and keeps the text; the banner says what went, and the Apply action
    // is left enabled on purpose, so that an author who recreates the state can commit it.
    void set_orphaned(bool orphaned, const QString& why);
    bool orphaned() const { return orphaned_; }

    // THE DOCUMENT THIS TEXT CAME FROM HAS BEEN REPLACED - File > Open, or File > New. From then
    // on the window is inert: it keeps its text, so an author can copy it out, and it commits
    // nothing. The names in its reference would otherwise resolve against a document the text was
    // never typed into, and a newly opened document that happens to use the name `idle` would
    // take an author's work from the one that is gone. That is the same reasoning the frame
    // applies to a selection on `ChangeScope::Reloaded`.
    void set_detached(bool detached);
    bool detached() const { return detached_; }

    // Everything the last compile said about THIS block, which the window marks and shows.
    void set_diagnostics(const std::vector<const CodeDiagnostic*>& items);
    // The diagnostic the status bar is showing, empty when there is none.
    QString diagnostic_text() const;

    // The editor's answer to a commit request: false, and a closing window stops closing.
    void set_commit_accepted(bool accepted) { commit_accepted_ = accepted; }

    // --- what a test drives ------------------------------------------------------------------

    CodeTextEdit* edit() const { return edit_; }
    QAction* action(const QString& object_name) const;
    const CodeBuffer& buffer() const { return buffer_; }
    // The gesture every commit goes through, so that a test can make one without a window
    // manager. Does nothing when the buffer holds what the document holds.
    void request_commit(CommitTrigger trigger);

Q_SIGNALS:
    // The window wants its text in the document. The editor answers with `mark_committed`, or
    // with `say` and `set_commit_accepted(false)`.
    void commit_requested(netlab::ui::CommitTrigger trigger);
    // The window has closed and may be forgotten.
    void closed();

protected:
    void closeEvent(QCloseEvent* event) override;
    // `QEvent::WindowDeactivate` is what "lost the focus" means for a window of its own: the
    // author went back to the diagram, or to another block of the same model.
    bool event(QEvent* event) override;

private Q_SLOTS:
    void on_text_changed();
    void on_cursor_moved();
    void on_undo();
    void on_redo();

private:
    void build_menus();
    void refresh_actions();
    void refresh_status();
    // Puts `buffer_.text()` into the widget without that counting as the user typing, and moves
    // the caret to where the buffer says the edit ended.
    void show_buffer();
    void place_caret(std::size_t offset);

    CodeBlockRef ref_;
    CodeBuffer buffer_;
    // True while the widget is being filled from the buffer or from the document. Every path
    // that could submit checks it: a widget that changes BECAUSE it is being refilled must not
    // produce an edit, which is the same rule the process editor's panel obeys.
    bool syncing_ = false;
    bool orphaned_ = false;
    bool detached_ = false;
    bool commit_accepted_ = true;
    QString message_;
    QString diagnostic_;

    CodeTextEdit* edit_ = nullptr;
    CodeHighlighter* colours_ = nullptr;
    QLabel* banner_ = nullptr;
    QLabel* caret_ = nullptr;
    QLabel* note_ = nullptr;
    QList<QAction*> actions_;
};

}  // namespace netlab::ui::proc
